package com.iosmaps.core.nav

import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.geometry.Offset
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
    class Piece { var at: LayoutCoordinates? = null; var radiusPx = 0f; var alpha: () -> Float = { 1f } }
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
            out[n++] = min(p.radiusPx, min(b.x - a.x, b.y - a.y) / 2); out[n++] = alpha
        }
        send(out.copyOf(n), saturation)
    }

    /** The trip screen is gone: no blur on the browse map. */
    fun clear() { pieces.clear(); send(FloatArray(0), 1f) }

    private fun send(now: FloatArray, saturation: Float) {
        if (now.contentEquals(sent) && saturation == sentSaturation) return
        if (now.size != sent.size) DiagLog.post("iosnav glass pieces=${now.size / 6}")
        sent = now; sentSaturation = saturation
        NativeCore.setGlass(now, saturation)
    }
}

/** This piece shows the map blurred behind it. [radius] = its corners; [alpha] follows its fade; [on] = false for a solid piece. */
internal fun Modifier.mapGlass(radius: Dp, on: Boolean = true, alpha: () -> Float = { 1f }): Modifier = if (!on) this else composed {
    val piece = remember { MapGlass.Piece() }
    piece.alpha = alpha
    piece.radiusPx = with(androidx.compose.ui.platform.LocalDensity.current) { radius.toPx() }
    DisposableEffect(piece) { MapGlass.pieces.add(piece); onDispose { MapGlass.pieces.remove(piece) } }
    onGloballyPositioned { piece.at = it }
}
