package com.iosmaps.core.nav

import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.drawWithCache
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.asAndroidPath
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.unit.Dp
import com.iosmaps.core.NativeCore
import com.iosmaps.rea.DiagLog
import kotlin.math.min

/**
 * MapGlass — the map blurred behind the trip screen's see-through pieces (owner 2026-12-24 "the blur behind the nav buttons and all pieces
 * doesn't show up"): turn sign with "Then" and the step list, the three round buttons, compass, recenter, traffic alert, arrival tray, Voice
 * Controls and the Map card. Compose cannot read the map's own surface, so each piece only says where it is ([mapGlass]) and the map renderer
 * draws the blur there, under Compose's tint (cpp/glass_gpu.hpp). [publish] runs once per frame from NavScreen and sends changes only.
 * Status: the blur itself is drawn and checked on the build box (hostcheck/glass_check.cpp); on a phone UNVERIFIED.
 */
internal object MapGlass {
    class Piece { var at: LayoutCoordinates? = null; var radius: () -> Float = { 0f }; var alpha: () -> Float = { 1f } }
    val pieces = LinkedHashSet<Piece>()
    private var sent = FloatArray(0)
    private var sentSaturation = 1f

    /** Main thread, once per frame. Positions include running slides and scales; the root is the map surface (both fill the window). */
    fun publish(saturation: Float) {
        val out = FloatArray(pieces.size * 6)
        var n = 0
        for (p in pieces) {
            val at = p.at?.takeIf { it.isAttached } ?: continue
            val alpha = p.alpha()
            val a = at.localToRoot(Offset.Zero); val b = at.localToRoot(Offset(at.size.width.toFloat(), at.size.height.toFloat()))
            if (alpha <= 0.01f || b.x - a.x < 1f || b.y - a.y < 1f) continue
            out[n++] = a.x; out[n++] = a.y; out[n++] = b.x - a.x; out[n++] = b.y - a.y
            out[n++] = min(p.radius(), min(b.x - a.x, b.y - a.y) / 2); out[n++] = alpha
        }
        send(out.copyOf(n), saturation)
    }

    /** The trip screen is gone: no blur until another screen says where its pieces are. Every piece leaves [pieces] by itself; those of the browse screen stay. */
    fun clear() { send(FloatArray(0), 1f) }

    private fun send(now: FloatArray, saturation: Float) {
        if (now.contentEquals(sent) && saturation == sentSaturation) return
        if (now.size != sent.size) DiagLog.post("iosnav glass pieces=${now.size / 6}")
        sent = now; sentSaturation = saturation
        NativeCore.setGlass(now, saturation)
    }
}

/** Keeps the blur under the pieces of a screen that is not the trip screen: said again whenever the window draws, so a still screen costs nothing. */
@androidx.compose.runtime.Composable
internal fun MapGlassFollows() {
    val view = androidx.compose.ui.platform.LocalView.current
    DisposableEffect(view) {
        val each = android.view.ViewTreeObserver.OnPreDrawListener { MapGlass.publish(1f); true }
        view.viewTreeObserver.addOnPreDrawListener(each)
        onDispose { view.viewTreeObserver.removeOnPreDrawListener(each); MapGlass.clear() }
    }
}

/** This piece shows the map blurred behind it. [radius] = its corners; [alpha] follows its fade; [on] = false for a solid piece. */
internal fun Modifier.mapGlass(radius: Dp, on: Boolean = true, alpha: () -> Float = { 1f }): Modifier = if (!on) this else mapGlass({ radius }, alpha)
/** The same for a piece whose corners change while it moves. */
internal fun Modifier.mapGlass(radius: () -> Dp, alpha: () -> Float): Modifier = composed {
    val piece = remember { MapGlass.Piece() }
    val density = androidx.compose.ui.platform.LocalDensity.current
    piece.alpha = alpha
    piece.radius = { with(density) { radius().toPx() } }
    DisposableEffect(piece) { MapGlass.pieces.add(piece); onDispose { MapGlass.pieces.remove(piece) } }
    onGloballyPositioned { piece.at = it }
}

/**
 * glassShadow — the soft grey shadow around a see-through trip piece, drawn only OUTSIDE its shape. Modifier.shadow must not be used on glass:
 * Android's elevation shadow is a ring with a coarse many-sided hole under the piece, and glass shows it (owner list row 42: lighter rectangle
 * in the turn sign and the arrival tray, eight-sided shape in the round buttons). setShadowLayer is hardware drawn from Android 9.
 * OURS: strength, blur and offset, chosen to look like the elevation shadow it replaces.
 */
internal fun Modifier.glassShadow(elevation: Dp, shape: Shape): Modifier = glassShadow(elevation, { 1f }) { shape }
/** The same for a piece whose corners change while it moves; [alpha] = how strong. */
internal fun Modifier.glassShadow(elevation: Dp, alpha: () -> Float, shape: () -> Shape): Modifier = drawWithCache {
    val path = Path().apply {
        when (val o = shape().createOutline(size, layoutDirection, this@drawWithCache)) {
            is Outline.Rectangle -> addRect(o.rect)
            is Outline.Rounded -> addRoundRect(o.roundRect)
            is Outline.Generic -> addPath(o.path)
        }
    }.asAndroidPath()
    val e = elevation.toPx()
    val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
    onDrawBehind {
        val strength = (0x38 * alpha().coerceIn(0f, 1f)).toInt()
        if (strength > 0) drawIntoCanvas {
            paint.setShadowLayer(1.5f * e, 0f, 0.5f * e, strength shl 24)
            val c = it.nativeCanvas
            c.save(); c.clipOutPath(path)
            // One pixel smaller on every side: the shape that casts the shadow would else leave a dark hairline along the clipped edge.
            if (size.width > 4f && size.height > 4f) c.scale((size.width - 2f) / size.width, (size.height - 2f) / size.height, size.width / 2, size.height / 2)
            c.drawPath(path, paint); c.restore()
        }
    }
}
