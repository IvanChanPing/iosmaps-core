package com.iosmaps.core.nav

import android.content.res.AssetManager
import android.graphics.Matrix
import android.graphics.Path
import android.graphics.RectF
import com.iosmaps.rea.DiagLog
import org.json.JSONObject

/**
 * NavArrows — the turn-by-turn maneuver arrow outlines (straight, left/right, U-turn, merge, exit, arrival, proceed) as
 * Android Paths. Port of the test app's IosNavArrows.java: assets/ios_nav_arrows.json holds each outline in a 56 x 56 pt
 * box (M/L/Q/C/Z commands, y down); [fit] scales it by ref/56 and centres its bounding box, as iOS places it.
 * Used by NavScreen (sign arrow, Then row, lanes, step list, Details). Loaded once, on first use.
 */
object NavArrows {
    private val paths = HashMap<String, Path>()
    private val bounds = HashMap<String, RectF>()
    @Volatile private var loaded = false

    @Synchronized fun load(assets: AssetManager) {
        if (loaded) return
        loaded = true
        try {
            val man = JSONObject(assets.open("ios_nav_arrows.json").bufferedReader().use { it.readText() }).getJSONObject("maneuvers")
            for (key in man.keys()) {
                val cmds = man.getJSONArray(key)
                val p = Path()   // nonzero winding, the CGContextFillPath default
                for (i in 0 until cmds.length()) {
                    val c = cmds.getJSONArray(i)
                    fun f(k: Int) = c.getDouble(k).toFloat()
                    when (c.getString(0)) {
                        "M" -> p.moveTo(f(1), f(2))
                        "L" -> p.lineTo(f(1), f(2))
                        "Q" -> p.quadTo(f(1), f(2), f(3), f(4))
                        "C" -> p.cubicTo(f(1), f(2), f(3), f(4), f(5), f(6))
                        "Z" -> p.close()
                    }
                }
                val r = RectF(); p.computeBounds(r, true)
                paths[key] = p; bounds[key] = r
            }
            DiagLog.post("iosnav arrows loaded=${paths.size}")
        } catch (e: Exception) {
            DiagLog.post("iosnav arrows load FAILED $e")   // arrows then draw nothing
        }
    }

    /** The outline scaled by refPx / 56 with its bounding box centred in a w x h box at (0,0); null if unknown. */
    fun fit(kind: String, refPx: Float, w: Float, h: Float): Path? {
        val src = paths[kind] ?: return null
        val b = bounds[kind] ?: return null
        val s = refPx / 56f
        val m = Matrix().apply { setTranslate(-b.centerX(), -b.centerY()); postScale(s, s); postTranslate(w / 2f, h / 2f) }
        return Path().also { src.transform(m, it) }
    }
}
