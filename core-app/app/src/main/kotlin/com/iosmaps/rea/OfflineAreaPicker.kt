package com.iosmaps.rea

import android.graphics.Paint
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.ClipOp
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.ImageShader
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathFillType
import androidx.compose.ui.graphics.ShaderBrush
import androidx.compose.ui.graphics.TileMode
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.pointerInteropFilter
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import com.iosmaps.core.NativeCore
import com.iosmaps.core.forwardTouch
import com.iosmaps.core.nav.MapGlass
import com.iosmaps.core.nav.glassShadow
import com.iosmaps.core.nav.mapGlass
import kotlinx.coroutines.delay
import kotlin.math.PI
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.log2
import kotlin.math.roundToInt
import kotlin.math.tan

/**
 * OfflineAreaPicker — the crop frame over the map and its panel, both hosted and moved by OfflinePages.kt, after a place was chosen in "Download New Map" or by "Resize" (OfflinePages.kt). After Apple's own
 * screen (films 12-14 and 27 in agent-work/sim-art/offline-film, iOS 26.2, 2026-12-25): the map is cut to the place (a town, or OWNER's wish: a street
 * address), a white frame with a handle at every corner and side lies around it, outside it a fine grey checkerboard; at the bottom a see-through panel
 * with "Calculating...", then "Size of selected map: 368.8 MB", and Cancel / Download. The map can be moved and zoomed under the frame, a handle
 * changes the frame. Maps already on the phone show as a grey outline reading OFFLINE MAP on its four sides. Sizes measured in the stills.
 * The size is asked for when the frame's rectangle rests. Logs "offline ..." without places. Status 2026-12-25: not seen on a phone yet.
 */
private const val POLL_MS = 200L

private fun mercator(lat: Double) = 0.5 - ln(tan(PI / 4 + Math.toRadians(lat) / 2)) / (2 * PI)
private fun latitude(y: Double) = Math.toDegrees(2 * kotlin.math.atan(kotlin.math.exp((0.5 - y) * 2 * PI)) - PI / 2)

/** [region]'s shape, as large as fits in the middle of [room]; never thinner than [least]. */
private fun frameFor(region: AppleSearch.Region, room: Rect, least: Float): Rect {
    val wide = (region.east - region.west) / 360; val high = mercator(region.south) - mercator(region.north)
    val s = minOf(room.width / wide, room.height / high)
    val w = (wide * s).toFloat().coerceIn(least, room.width); val h = (high * s).toFloat().coerceIn(least, room.height)
    return Rect(Offset(room.center.x - w / 2, room.center.y - h / 2), Size(w, h))
}

/** Puts the map so that [region] fills [frame], at once as on the iPhone; the frame is centred from left to right. */
private fun cutInto(region: AppleSearch.Region, frame: Rect, height: Float, density: Float) {
    val top = mercator(region.north); val bottom = mercator(region.south)
    val world = minOf(frame.width / ((region.east - region.west) / 360), frame.height / (bottom - top))   // pixels around the whole earth
    NativeCore.followTo(latitude((top + bottom) / 2), (region.west + region.east) / 2, log2(world / (256.0 * density)), 0.0, 0.0, (frame.center.y / height).toDouble(), 0.0, 0)
}

/** The rectangle of the earth inside [f]; null = a corner lies in the sky. */
private fun regionIn(f: Rect): AppleSearch.Region? {
    val p = listOf(f.topLeft, f.topRight, f.bottomLeft, f.bottomRight).map { NativeCore.unproject(it.x, it.y) ?: return null }
    return AppleSearch.Region(p.minOf { it[0] }, p.minOf { it[1] }, p.maxOf { it[0] }, p.maxOf { it[1] })
}

/** The crop rectangle on the screen, shared by the frame and the panel. */
internal class CropFrame {
    var rect by mutableStateOf(Rect.Zero)
    fun pixels() = android.graphics.Rect(rect.left.roundToInt(), rect.top.roundToInt(), rect.right.roundToInt(), rect.bottom.roundToInt())
}

/** Under the pages: takes the fingers on to the map, and while [framed] draws the frame. When it comes up the map is cut to the place and the frame closes in. */
@OptIn(ExperimentalComposeUiApi::class)
@Composable
internal fun OfflineFrame(pick: OfflineMaps.Pick, crop: CropFrame, framed: Boolean) {
    val ctx = LocalContext.current; val density = LocalDensity.current
    val show = remember(pick) { Animatable(0f) }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val w = constraints.maxWidth.toFloat(); val h = constraints.maxHeight.toFloat(); val dp = density.density
        val top = WindowInsets.statusBars.getTop(density); val bottom = WindowInsets.navigationBars.getBottom(density)
        val room = Rect(35 * dp, top + 35 * dp, w - 35 * dp, maxOf(h - bottom - (8 + PANEL_HIGH.value + 35) * dp, top + 195 * dp))
        val least = minOf(96 * dp, minOf(room.width, room.height) / 2)   // a phone lying on its side has little room
        var outlines by remember { mutableStateOf<List<FloatArray>>(emptyList()) }
        LaunchedEffect(pick, framed, w, h) {
            if (!framed) { show.snapTo(0f); return@LaunchedEffect }
            crop.rect = frameFor(pick.region, room, least)
            cutInto(pick.region, crop.rect, h, dp)
            show.animateTo(1f, tween(380, easing = Rise))
            var last: AppleSearch.Region? = null; var asked: AppleSearch.Region? = null; var sky = false
            while (true) {   // asks when the rectangle has been the same twice; while it changes the old size goes
                val now = regionIn(crop.rect)
                if (now == null) { if (!sky) { OfflineMaps.clearOffer(); OfflineMaps.say("Move the frame off the sky.") }; sky = true; asked = null }
                else if (now != asked) {
                    if (now == last) { asked = now; OfflineMaps.offer(ctx, now) } else if (asked != null || sky) { asked = null; OfflineMaps.clearOffer() }
                    sky = false
                }
                last = now
                delay(POLL_MS)
            }
        }
        LaunchedEffect(OfflineMaps.areas, framed) {   // the outlines follow the map
            val known = if (framed) OfflineMaps.areas.mapNotNull { it.region } else emptyList()
            if (known.isEmpty()) { outlines = emptyList(); return@LaunchedEffect }
            val at = known.flatMap { r -> listOf(r.north, r.west, r.north, r.east, r.south, r.east, r.south, r.west) }.toDoubleArray()
            val xy = FloatArray(at.size); var picture = -1L
            while (true) {
                withFrameNanos {}
                val id = NativeCore.project(at, xy)
                if (id != picture) { picture = id; outlines = known.indices.map { xy.copyOfRange(it * 8, it * 8 + 8) }.filter { q -> q.none(Float::isNaN) } }
            }
        }
        Box(Modifier.fillMaxSize().semantics { contentDescription = "Map" }.pointerInteropFilter { if (framed) forwardTouch(it); true })
        val checks = remember(dp) { checkerboard((8 * dp).roundToInt().coerceAtLeast(1)) }
        Canvas(Modifier.fillMaxSize()) {
            val s = show.value
            if (framed && s > 0f) {
                outlines.forEach { drawOutline(it, dp) }
                val edge = Rect(-6 * dp, -6 * dp, w + 6 * dp, h + 6 * dp); val f = crop.rect
                drawFrame(Rect(mix(edge.left, f.left, s), mix(edge.top, f.top, s), mix(edge.right, f.right, s), mix(edge.bottom, f.bottom, s)), checks, dp)
            }
        }
        // handles — 44 pt of touch around each corner and the middle of each side.
        if (framed) for ((x, y) in listOf(0 to 0, 1 to 0, 2 to 0, 0 to 1, 2 to 1, 0 to 2, 1 to 2, 2 to 2)) Box(
            Modifier.offset { val f = crop.rect; IntOffset((f.left + f.width * x / 2 - 22 * dp).roundToInt(), (f.top + f.height * y / 2 - 22 * dp).roundToInt()) }.size(44.dp)
                .semantics { contentDescription = "Handle " + listOf("top", "middle", "bottom")[y] + " " + listOf("left", "centre", "right")[x] }
                .pointerInput(pick, w, h) {
                    detectDragGestures { change, d ->
                        change.consume(); val f = crop.rect
                        crop.rect = Rect(if (x == 0) (f.left + d.x).coerceIn(room.left, f.right - least) else f.left, if (y == 0) (f.top + d.y).coerceIn(room.top, f.bottom - least) else f.top,
                            if (x == 2) (f.right + d.x).coerceIn(f.left + least, room.right) else f.right, if (y == 2) (f.bottom + d.y).coerceIn(f.top + least, room.bottom) else f.bottom)
                    }
                })
    }
}

/** Height of the panel without the space under it. */
internal val PANEL_HIGH = 120.dp

/** panel — see-through box with the blurred map behind it at the bottom: grey "Calculating…" or the size, and the two capsules. Thicker while a page passes under it. */
@Composable
internal fun OfflinePanel(framed: Boolean, modifier: Modifier, cancel: () -> Unit, download: (OfflineMaps.Offer) -> Unit) {
    DisposableEffect(Unit) { onDispose { MapGlass.clear() } }
    LaunchedEffect(Unit) { while (true) { withFrameNanos {}; MapGlass.publish(1f) } }
    val last = remember { arrayOfNulls<OfflineMaps.Offer>(1) }; if (framed) last[0] = OfflineMaps.offered   // the size stays on the panel while it leaves (films 09, 13)
    val o = last[0]; val night = MapsAppearance.night; val shape = RoundedCornerShape(38.dp)
    val thick by animateFloatAsState(if (framed) 0.65f else 0.93f, tween(300), label = "thick")
    val blue by animateFloatAsState(if (o != null) 1f else 0f, tween(250), label = "blue")
    Column(modifier.navigationBarsPadding().padding(8.dp).widthIn(max = 480.dp).fillMaxWidth().height(PANEL_HIGH).glassShadow(6.dp, shape).clip(shape).mapGlass(38.dp)
        .background((if (night) Color(0xFF1C1C1E) else Color(0xFFF4F4F6)).copy(alpha = thick)).clickable(interactionSource = null, indication = null) {}
        .padding(start = 15.dp, end = 15.dp, top = 14.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.fillMaxWidth().height(38.dp), contentAlignment = Alignment.Center) {
            OfflineText(OfflineMaps.message?.takeIf { framed } ?: when {
                o == null -> "Calculating…"
                o.bytes == 0L -> "Already on this phone"
                else -> "Size of selected map: ${OfflineMaps.megabytes(o.size)}" + if (OfflineMaps.autoUpdate) "\nUpdates will be downloaded automatically" else ""
            }, 14.5f, if (night) Color(0xFFAEAEB2) else Color(0xFF65696B), lines = 2, align = TextAlign.Center)
        }
        Row(Modifier.padding(top = 10.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Capsule("Cancel", Color(0x33787880), MapsAppearance.foreground, framed, Modifier.weight(1f), cancel)
            Capsule("Download", androidx.compose.ui.graphics.lerp(Color(0x33787880), OfflineLook.blue, blue), Color.White.copy(alpha = 0.6f + 0.4f * blue), o != null && framed, Modifier.weight(1f)) { o?.let(download) }
        }
    }
}

@Composable
private fun Capsule(text: String, fill: Color, ink: Color, enabled: Boolean, modifier: Modifier, onClick: () -> Unit) =
    OfflineText(text, 17f, ink, FontWeight.Medium, modifier.height(43.dp).clip(CircleShape).background(fill).clickable(enabled = enabled, role = Role.Button, onClick = onClick).wrapContentSize(Alignment.Center))

/** Squares of [cell] pixels, in turn a little and a little more dark, repeated over the whole screen. */
private fun checkerboard(cell: Int): ShaderBrush {
    val b = ImageBitmap(2 * cell, 2 * cell); val c = androidx.compose.ui.graphics.Canvas(b); val p = androidx.compose.ui.graphics.Paint()
    for (y in 0..1) for (x in 0..1) {
        p.color = Color.Black.copy(alpha = if (x == y) 0.17f else 0.23f)
        c.drawRect((x * cell).toFloat(), (y * cell).toFloat(), ((x + 1) * cell).toFloat(), ((y + 1) * cell).toFloat(), p)
    }
    return ShaderBrush(ImageShader(b, TileMode.Repeated, TileMode.Repeated))
}

/** cropFrame — checkerboard outside, white line of 3 pt with round corners, and outside that line the handles: 24 pt long, 4 pt thick, flat ends. */
private fun DrawScope.drawFrame(f: Rect, checks: ShaderBrush, dp: Float) {
    val r = 16 * dp
    val outside = Path().apply { fillType = PathFillType.EvenOdd; addRect(Rect(Offset.Zero, size)); addRoundRect(RoundRect(f, CornerRadius(r))) }
    drawPath(outside, checks)
    val g = f.inflate(3.5f * dp); val gr = r + 3.5f * dp; val long = 24 * dp; val white = Color.White.copy(alpha = 0.87f); val thick = Stroke(4 * dp)
    for (right in listOf(false, true)) for (low in listOf(false, true)) {
        val x = if (right) g.right else g.left; val y = if (low) g.bottom else g.top; val sx = if (right) -1 else 1; val sy = if (low) -1 else 1
        drawPath(Path().apply { moveTo(x, y + sy * long); lineTo(x, y + sy * gr); quarter(x, y, sx, sy, gr); lineTo(x + sx * long, y) }, white, style = thick)
    }
    for (y in listOf(g.top, g.bottom)) drawLine(white, Offset(g.center.x - long / 2, y), Offset(g.center.x + long / 2, y), 4 * dp)
    for (x in listOf(g.left, g.right)) drawLine(white, Offset(x, g.center.y - long / 2), Offset(x, g.center.y + long / 2), 4 * dp)
    drawRoundRect(Color.White, f.topLeft, f.size, CornerRadius(r), Stroke(3 * dp))
}
/** Quarter circle from the side line to the top or bottom line, around the corner ([x], [y]). */
private fun Path.quarter(x: Float, y: Float, sx: Int, sy: Int, r: Float) {
    val k = 0.4477f * r   // 1 - 0.5523, the usual curve for a quarter circle
    cubicTo(x, y + sy * k, x + sx * k, y, x + sx * r, y)
}

/** offlineOutline — a map already on the phone: grey line of 3 pt, outside it a paler band of 7 pt, and "OFFLINE MAP" inside along each side.
 *  [q] = its corners on the screen: upper left, upper right, lower right, lower left. */
private fun DrawScope.drawOutline(q: FloatArray, dp: Float) {
    val p = Path().apply { moveTo(q[0], q[1]); lineTo(q[2], q[3]); lineTo(q[4], q[5]); lineTo(q[6], q[7]); close() }
    val round = androidx.compose.ui.graphics.PathEffect.cornerPathEffect(7 * dp)
    clipPath(p, ClipOp.Difference) { drawPath(p, Color.Black.copy(alpha = 0.12f), style = Stroke(17 * dp, pathEffect = round)) }
    drawPath(p, Color.Black.copy(alpha = 0.35f), style = Stroke(3 * dp, pathEffect = round))
    drawIntoCanvas { canvas ->
        val c = canvas.nativeCanvas; val text = "OFFLINE MAP"
        val ink = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 10.5f * dp; letterSpacing = 0.1f; textAlign = Paint.Align.CENTER; typeface = android.graphics.Typeface.DEFAULT_BOLD }
        val room = ink.measureText(text) + 24 * dp
        val mx = (q[0] + q[2] + q[4] + q[6]) / 4; val my = (q[1] + q[3] + q[5] + q[7]) / 4
        // each side from its left to its right end, or from its upper to its lower end, so the words read the same way as on the iPhone
        for ((a, b) in listOf(0 to 1, 3 to 2, 0 to 3, 1 to 2)) {
            val dx = q[2 * b] - q[2 * a]; val dy = q[2 * b + 1] - q[2 * a + 1]; val long = hypot(dx, dy)
            if (long < room) continue
            var x = (q[2 * a] + q[2 * b]) / 2; var y = (q[2 * a + 1] + q[2 * b + 1]) / 2
            val inward = if ((mx - x) * -dy + (my - y) * dx > 0) 1 else -1
            x += inward * -dy / long * 10 * dp; y += inward * dx / long * 10 * dp
            c.save(); c.translate(x, y); c.rotate(Math.toDegrees(atan2(dy, dx).toDouble()).toFloat())
            val base = -(ink.ascent() + ink.descent()) / 2
            ink.style = Paint.Style.STROKE; ink.strokeWidth = 2.5f * dp; ink.color = 0xB3FFFFFF.toInt(); c.drawText(text, 0f, base, ink)
            ink.style = Paint.Style.FILL; ink.color = 0xFF6B6E70.toInt(); c.drawText(text, 0f, base, ink)
            c.restore()
        }
    }
}
