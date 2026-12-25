package com.iosmaps.core.nav

import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PorterDuff
import android.graphics.PorterDuffXfermode
import android.graphics.Shader
import android.graphics.Typeface
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.iosmaps.rea.flyover.FlyoverRules
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * NavGlyphs — the drawn symbols of the nav screen, ported from the test app's IosNavView inner Views (ArrowView, LaneStrip,
 * NavIcon, CompassView, ShieldSpan) onto Compose Canvas (same android.graphics drawing). SF Symbols are not on Android,
 * so the round-button glyphs are drawn shapes (STAND-IN, as in the test app).
 */

/** maneuverArrow — the turn arrow outline (NavArrows), centred, scaled to [refPt] pt; "start" = ring + dot + arrow up. */
@Composable
fun ArrowGlyph(kind: String, refPt: Float, color: Int, modifier: Modifier) {
    val paint = remember { Paint(Paint.ANTI_ALIAS_FLAG) }
    Canvas(modifier) {
        paint.color = color; paint.style = Paint.Style.FILL
        val c = drawContext.canvas.nativeCanvas
        if (kind == "start") {
            val s = min(size.width, size.height) * 0.9f; val cx = size.width / 2; val top = (size.height - s) / 2
            val r = s * 0.17f; val cy = top + s - r - s * 0.04f
            paint.style = Paint.Style.STROKE; paint.strokeWidth = s * 0.07f; c.drawCircle(cx, cy, r, paint)
            paint.style = Paint.Style.FILL; c.drawCircle(cx, cy, r * 0.42f, paint)
            c.drawRect(cx - s * 0.045f, top + s * 0.3f, cx + s * 0.045f, cy - r - s * 0.06f, paint)
            val h = Path().apply { moveTo(cx, top); lineTo(cx + s * 0.22f, top + s * 0.32f); lineTo(cx - s * 0.22f, top + s * 0.32f); close() }
            c.drawPath(h, paint)
            return@Canvas
        }
        NavArrows.fit(kind, refPt * density, size.width, size.height)?.let { c.drawPath(it, paint) }
    }
}

/**
 * laneStrip — one arrow per lane (25 pt outlines), lanes you need white, the others faded (alpha 90); lane width 60 pt
 * (51 at density <= 2), height 25 + 16; edge fade over the outer half of the first and last lane (REA start/end 0.5).
 */
@Composable
fun LaneStrip(kinds: List<String>, lit: List<Boolean>, color: Int) {
    val laneW: Dp = if (androidx.compose.ui.platform.LocalDensity.current.density <= 2f) 51.dp else 60.dp
    val on = remember { Paint(Paint.ANTI_ALIAS_FLAG) }
    val off = remember { Paint(Paint.ANTI_ALIAS_FLAG) }
    val fade = remember { Paint().apply { xfermode = PorterDuffXfermode(PorterDuff.Mode.DST_IN) } }
    Canvas(Modifier.size(laneW * kinds.size, 41.dp)) {
        on.color = color; off.color = color; off.alpha = 90
        val c = drawContext.canvas.nativeCanvas
        val w = size.width / kinds.size
        val layer = c.saveLayer(0f, 0f, size.width, size.height, null)
        kinds.forEachIndexed { i, k ->
            val p = NavArrows.fit(k, 25 * density, w, size.height) ?: return@forEachIndexed
            c.save(); c.translate(i * w, 0f); c.drawPath(p, if (lit.getOrElse(i) { false }) on else off); c.restore()
        }
        val f = w * 0.5f / size.width
        fade.shader = LinearGradient(0f, 0f, size.width, 0f, intArrayOf(0, 0xFF000000.toInt(), 0xFF000000.toInt(), 0),
            floatArrayOf(0f, min(0.5f, f), maxOf(0.5f, 1f - f), 1f), Shader.TileMode.CLAMP)
        c.drawRect(0f, 0f, size.width, size.height, fade)
        c.restoreToCount(layer)
    }
}

private fun tune(k: String, d: Double) = FlyoverRules.dbl(k, d).toFloat()

/**
 * NavGlyph — round-button symbols in a 60-unit box: route (overview) / tbt (turn-by-turn) / audio0 1 2 (speaker + waves /
 * + warning / slashed) / recenter / list / pin / wave0 1 2 (volume) / report / layers, mapstd, globe, cube, glass (Map card).
 */
@Composable
fun NavGlyph(kind: String, ink: Int, modifier: Modifier, holeInk: Int = 0xFFFFFFFF.toInt()) {
    val p = remember { Paint(Paint.ANTI_ALIAS_FLAG) }
    Canvas(modifier) { drawGlyph(kind, ink, holeInk, p) }
}

private fun DrawScope.drawGlyph(kind: String, ink: Int, hole: Int, p: Paint) {
    val c = drawContext.canvas.nativeCanvas
    val u = min(size.width, size.height) / 60f
    c.save(); c.translate((size.width - 60 * u) / 2, (size.height - 60 * u) / 2); c.scale(u, u)
    p.color = ink; p.style = Paint.Style.FILL; p.strokeCap = Paint.Cap.ROUND; p.strokeJoin = Paint.Join.ROUND
    when (kind) {
        "layers", "mapstd", "globe", "cube", "glass", "lights" -> {
            val cx = tune("NAV_MAP_GLYPH_CENTER_X", 30.0); val cy = tune("NAV_MAP_GLYPH_CENTER_Y", 30.0)
            val rx = tune("NAV_MAP_GLYPH_RADIUS_X", 14.0); val ry = tune("NAV_MAP_GLYPH_RADIUS_Y", 14.0)
            p.style = Paint.Style.STROKE; p.strokeWidth = tune("NAV_MAP_GLYPH_STROKE_PT", 2.6)
            val path = Path()
            when (kind) {
                "layers" -> {
                    val rise = tune("NAV_MAP_LAYERS_RISE_PT", 7.0); val gap = tune("NAV_MAP_LAYERS_GAP_PT", 7.0)
                    path.moveTo(cx, cy - rise - gap); path.lineTo(cx + rx, cy - gap); path.lineTo(cx, cy + rise - gap); path.lineTo(cx - rx, cy - gap); path.close()
                    for (i in 0 until 2) { val y = cy + i * gap; path.moveTo(cx - rx, y); path.lineTo(cx, y + rise); path.lineTo(cx + rx, y) }
                }
                "mapstd" -> {
                    val fold = tune("NAV_MAP_FOLD_OFFSET_PT", 5.0); val x = rx / 3
                    path.moveTo(cx - rx, cy - ry + fold); path.lineTo(cx - x, cy - ry); path.lineTo(cx + x, cy - ry + fold); path.lineTo(cx + rx, cy - ry)
                    path.lineTo(cx + rx, cy + ry - fold); path.lineTo(cx + x, cy + ry); path.lineTo(cx - x, cy + ry - fold); path.lineTo(cx - rx, cy + ry); path.close()
                    path.moveTo(cx - x, cy - ry); path.lineTo(cx - x, cy + ry - fold); path.moveTo(cx + x, cy - ry + fold); path.lineTo(cx + x, cy + ry)
                }
                "globe" -> {
                    c.drawOval(cx - rx, cy - ry, cx + rx, cy + ry, p)
                    val mer = tune("NAV_MAP_GLOBE_MERIDIAN_PT", 6.0)
                    c.drawOval(cx - mer, cy - ry, cx + mer, cy + ry, p); c.drawLine(cx - rx, cy, cx + rx, cy, p)
                }
                "lights" -> {   // a traffic light: case with three lamps
                    c.drawRoundRect(cx - rx * 0.6f, cy - ry, cx + rx * 0.6f, cy + ry, 6f, 6f, p)
                    for (i in -1..1) c.drawCircle(cx, cy + i * ry * 0.58f, 1.9f, p)
                }
                "glass" -> {
                    val rad = tune("NAV_MAP_GLASS_RADIUS_PT", 4.0); val shine = tune("NAV_MAP_GLASS_SHINE_PT", 6.0)
                    c.drawRoundRect(cx - rx, cy - ry, cx + rx, cy + ry, rad, rad, p)
                    path.moveTo(cx - shine, cy + shine); path.lineTo(cx + shine, cy - shine)
                }
                else -> {
                    val top = tune("NAV_MAP_CUBE_TOP_PT", 7.0)
                    path.moveTo(cx, cy - ry); path.lineTo(cx + rx, cy - top); path.lineTo(cx + rx, cy + top); path.lineTo(cx, cy + ry)
                    path.lineTo(cx - rx, cy + top); path.lineTo(cx - rx, cy - top); path.close()
                    path.moveTo(cx - rx, cy - top); path.lineTo(cx, cy); path.lineTo(cx + rx, cy - top); path.moveTo(cx, cy); path.lineTo(cx, cy + ry)
                }
            }
            c.drawPath(path, p)
        }
        "route" -> {
            p.style = Paint.Style.STROKE; p.strokeWidth = 2.6f
            c.drawCircle(21f, 19f, 3.2f, p)
            c.drawPath(Path().apply { moveTo(23f, 22f); cubicTo(30f, 30f, 26f, 34f, 33f, 37f); cubicTo(37f, 39f, 38f, 40f, 39f, 41f) }, p)
            p.style = Paint.Style.FILL; c.drawCircle(40f, 42f, 4.2f, p)
        }
        "report" -> {
            val b = Path().apply { addRoundRect(17f, 18f, 43f, 37f, 5f, 5f, Path.Direction.CW); moveTo(22f, 36f); lineTo(22f, 43f); lineTo(29f, 36f); close() }
            c.drawPath(b, p)
            p.color = hole; c.drawRoundRect(28.6f, 21.5f, 31.4f, 30f, 1.4f, 1.4f, p); c.drawCircle(30f, 33.2f, 1.6f, p)
        }
        "list" -> for (i in 0 until 3) {
            val y = 21f + i * 9f
            c.drawCircle(18f, y, 2.2f, p); c.drawRoundRect(24f, y - 1.5f, 43f, y + 1.5f, 1.5f, 1.5f, p)
        }
        "pin" -> {
            p.color = 0xFFE8386A.toInt(); c.drawCircle(30f, 30f, 24f, p)
            p.color = 0xFFFFFFFF.toInt(); c.drawCircle(30f, 25f, 6f, p); c.drawRoundRect(28.6f, 27f, 31.4f, 40f, 1.4f, 1.4f, p)
        }
        "tbt" -> {
            p.style = Paint.Style.STROKE; p.strokeWidth = 2.6f; c.drawLine(30f, 14f, 30f, 21f, p)
            p.style = Paint.Style.FILL
            c.drawPath(Path().apply { moveTo(30f, 24f); lineTo(40f, 46f); lineTo(30f, 40f); lineTo(20f, 46f); close() }, p)
        }
        "recenter" -> c.drawPath(Path().apply { moveTo(42f, 17f); lineTo(33f, 43f); lineTo(29f, 31f); lineTo(17f, 27f); close() }, p)
        "wave0", "wave1", "wave2" -> {
            p.style = Paint.Style.STROKE; p.strokeWidth = 2.6f
            val sc = if (kind == "wave0") 0.45f else if (kind == "wave1") 0.72f else 1f
            val hs = floatArrayOf(6f, 12f, 20f, 14f, 20f, 12f, 6f)
            for (i in hs.indices) { val x = 20.4f + i * 3.2f; val hh = hs[i] * sc; c.drawLine(x, 30 - hh / 2, x, 30 + hh / 2, p) }
        }
        else -> {   // audio0 / audio1 / audio2
            c.drawPath(Path().apply { moveTo(17f, 26f); lineTo(22f, 26f); lineTo(29f, 20f); lineTo(29f, 40f); lineTo(22f, 34f); lineTo(17f, 34f); close() }, p)
            p.style = Paint.Style.STROKE; p.strokeWidth = 2.4f
            when (kind) {
                "audio0" -> { c.drawArc(26f, 24f, 36f, 36f, -50f, 100f, false, p); c.drawArc(25f, 19f, 43f, 41f, -50f, 100f, false, p) }
                "audio1" -> {
                    p.style = Paint.Style.FILL
                    c.drawPath(Path().apply { moveTo(38f, 23f); lineTo(45f, 37f); lineTo(31f, 37f); close() }, p)
                    p.color = hole; c.drawRect(37.3f, 27.5f, 38.7f, 32.5f, p); c.drawCircle(38f, 34.6f, 0.9f, p)
                }
                else -> c.drawLine(16f, 18f, 44f, 42f, p)
            }
        }
    }
    c.restore()
}

/** compass — tick ring that turns with the map (red north mark) and the heading's letter in the middle (STAND-IN art). */
@Composable
fun CompassGlyph(bearingDeg: Double, ink: Int, modifier: Modifier) {
    val p = remember { Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL) } }
    val dirs = remember { arrayOf("N", "NE", "E", "SE", "S", "SW", "W", "NW") }
    Canvas(modifier) {
        val c = drawContext.canvas.nativeCanvas
        val dp = density
        val cx = size.width / 2; val cy = size.height / 2; val r = min(size.width, size.height) / 2 - 6 * dp
        c.save(); c.rotate((-bearingDeg).toFloat(), cx, cy)
        p.style = Paint.Style.STROKE; p.strokeCap = Paint.Cap.ROUND
        for (i in 1 until 12) {
            val major = i % 3 == 0
            p.color = if (major) ink else ((ink.ushr(24) * 0.45f).roundToInt() shl 24) or (ink and 0xFFFFFF)
            p.strokeWidth = (if (major) 2f else 1.4f) * dp
            val a = Math.toRadians(i * 30.0); val r0 = r - (if (major) 5f else 3.5f) * dp
            c.drawLine(cx + sin(a).toFloat() * r0, cy - cos(a).toFloat() * r0, cx + sin(a).toFloat() * r, cy - cos(a).toFloat() * r, p)
        }
        p.style = Paint.Style.FILL; p.color = 0xFFFF3B30.toInt()
        c.drawPath(Path().apply { moveTo(cx, cy - r - dp); lineTo(cx + 3.5f * dp, cy - r + 5 * dp); lineTo(cx - 3.5f * dp, cy - r + 5 * dp); close() }, p)
        c.restore()
        val b = ((bearingDeg % 360) + 360) % 360
        val d = dirs[(Math.round(b / 45.0) % 8).toInt()]
        p.color = ink; p.textSize = (if (d.length > 1) 15 else 20) * dp
        c.drawText(d, cx, cy - (p.descent() + p.ascent()) / 2, p)
    }
}

/**
 * routeShield — inline road shield in the sign text: Interstate (type 84000001) = blue with a red top band and white
 * number, US route (84000011) = white with black number, others = white rounded box (STAND-IN shapes, as the test app).
 */
@Composable
fun ShieldGlyph(text: String, type: String, modifier: Modifier) {
    val p = remember { Paint(Paint.ANTI_ALIAS_FLAG) }
    Canvas(modifier) {
        val c = drawContext.canvas.nativeCanvas
        val h = size.height; val wAll = size.width
        val l = h * 0.15f; val r = wAll - h * 0.15f; val w = r - l
        val tt = 0f; val bb = h; val cx = (l + r) / 2; val cy = h / 2
        val inter = type == "84000001"; val us = type == "84000011"
        val sh = Path()
        if (inter || us) {
            sh.moveTo(l, tt + h * 0.08f)
            sh.quadTo(cx, tt - h * 0.06f, r, tt + h * 0.08f)
            sh.cubicTo(r + w * 0.06f, tt + h * 0.55f, cx + w * 0.25f, bb - h * 0.05f, cx, bb)
            sh.cubicTo(cx - w * 0.25f, bb - h * 0.05f, l - w * 0.06f, tt + h * 0.55f, l, tt + h * 0.08f)
            sh.close()
        } else sh.addRoundRect(l, tt + h * 0.08f, r, bb - h * 0.08f, h * 0.15f, h * 0.15f, Path.Direction.CW)
        p.style = Paint.Style.FILL; p.color = if (inter) 0xFF1E63D6.toInt() else 0xFFFFFFFF.toInt()
        c.drawPath(sh, p)
        if (inter) { c.save(); c.clipPath(sh); p.color = 0xFFE8343A.toInt(); c.drawRect(l - w, tt - h, r + w, tt + h * 0.3f, p); c.restore() }
        p.style = Paint.Style.STROKE; p.strokeWidth = h * 0.06f; p.color = if (inter) 0xFFFFFFFF.toInt() else 0xFF1C1C1E.toInt()
        c.drawPath(sh, p)
        p.style = Paint.Style.FILL; p.textSize = h * 0.55f; p.typeface = Typeface.DEFAULT_BOLD; p.textAlign = Paint.Align.CENTER
        p.color = if (inter) 0xFFFFFFFF.toInt() else 0xFF1C1C1E.toInt()
        c.drawText(text, cx, cy + (if (inter) h * 0.12f else h * 0.05f) - (p.descent() + p.ascent()) / 2, p)
    }
}
