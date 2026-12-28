package com.iosmaps.rea

import android.graphics.Bitmap
import android.os.Handler
import android.os.Looper
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import kotlin.concurrent.thread

/**
 * GlassBackdrop — real blur behind the glass panels (user 2026-11-30: "glass but make the transparent stuff blur").
 *
 * Google's MapView draws into a SurfaceView, so Compose/RenderEffect blur cannot see the map behind a panel.
 * Instead: whenever the camera settles, MainActivity takes GoogleMap.snapshot(), this object shrinks it to
 * 1/[DOWNSCALE] and box-blurs it on a worker thread, and every Modifier.glass surface draws its own slice of
 * that blurred picture under its translucent white body (IosChrome.glass). While the camera moves the old
 * picture would be misaligned, so [shown] goes false and the panels fade back to plain translucency until the
 * next snapshot. UPDATE 2026-11-30 (user: "the blur would not exist during moving" = unacceptable): the blur now
 * STAYS during camera moves — MainActivity re-projects the snapshot's centre LatLng every move frame ([setTransform]:
 * pixel shift + zoom scale) so the old picture slides/scales with the map, and keeps taking fresh snapshots back to back
 * while moving ([snapshotInFlight]). Tunables: [DOWNSCALE], [BLUR_RADIUS], [BLUR_PASSES]; panel fill with blur = ChromeGlass.blurFill.
 * Logs "glass backdrop ..." to DiagLog. Phone visuals unverified by me.
 */
object GlassBackdrop {
    // lighter frost (user 2026-11-30 "the blur makes it opaque"): 1/4 scale, 2 passes of radius 3 ≈ 15 px blur
    const val DOWNSCALE = 4
    private const val BLUR_RADIUS = 3
    private const val BLUR_PASSES = 2

    /** Blurred map picture at 1/[DOWNSCALE] scale; null until the first snapshot. */
    var image by mutableStateOf<ImageBitmap?>(null); private set
    /** Window position (px) of the map's top-left corner when [image] was taken. */
    var mapOrigin by mutableStateOf(Offset.Zero); private set
    /** True once a picture exists (kept true while the camera moves). */
    var shown by mutableStateOf(false); private set
    /** Camera the current [image] was taken at (centre + zoom), re-projected by MainActivity on every move. */
    var snapTarget: com.iosmaps.rea.coremap.LatLng? = null; private set
    var snapZoom = 0f; private set
    /** Where the snapshot's centre now sits relative to the map centre (px), and the zoom scale since the snapshot. */
    var shift by mutableStateOf(Offset.Zero); private set
    var zoomScale by mutableStateOf(1f); private set
    /** One snapshot at a time; MainActivity requests the next as soon as this one is processed. */
    @Volatile var snapshotInFlight = false
    var onImage: () -> Unit = {}
    private var gen = 0
    private var logCount = 0
    private val main = Handler(Looper.getMainLooper())

    fun setTransform(s: Offset, k: Float) { shift = s; zoomScale = k }

    /** Called with a fresh GoogleMap.snapshot() bitmap, the map view's window origin and the camera it shows. */
    fun update(snapshot: Bitmap, origin: Offset, target: com.iosmaps.rea.coremap.LatLng, zoom: Float) {
        val g = ++gen
        thread(name = "GlassBlur") {
            val t0 = System.currentTimeMillis()
            val w = (snapshot.width / DOWNSCALE).coerceAtLeast(1); val h = (snapshot.height / DOWNSCALE).coerceAtLeast(1)
            val soft = if (snapshot.config == Bitmap.Config.HARDWARE) snapshot.copy(Bitmap.Config.ARGB_8888, false) else snapshot
            val small = Bitmap.createScaledBitmap(soft, w, h, true)
            val px = IntArray(w * h); small.getPixels(px, 0, w, 0, 0, w, h)
            repeat(BLUR_PASSES) { boxBlur(px, w, h, BLUR_RADIUS) }
            val out = Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888)
            main.post {
                snapshotInFlight = false
                if (g != gen) return@post
                image = out.asImageBitmap(); mapOrigin = origin; shown = true
                snapTarget = target; snapZoom = zoom; onImage()
                if (++logCount % 30 == 1) DiagLog.post("glass backdrop #$logCount ${w}x$h in ${System.currentTimeMillis() - t0} ms") // throttled: snapshots run back to back while moving
            }
        }
    }

    /** Separable box blur (horizontal then vertical), in place, ARGB channels. */
    private fun boxBlur(px: IntArray, w: Int, h: Int, r: Int) {
        val tmp = IntArray(px.size)
        fun pass(src: IntArray, dst: IntArray, len: Int, lines: Int, step: Int, lineStep: Int) {
            val div = 2 * r + 1
            for (l in 0 until lines) {
                var a = 0; var rr = 0; var gg = 0; var bb = 0
                val base = l * lineStep
                for (i in -r..r) {
                    val c = src[base + i.coerceIn(0, len - 1) * step]
                    a += c ushr 24; rr += (c shr 16) and 255; gg += (c shr 8) and 255; bb += c and 255
                }
                for (i in 0 until len) {
                    dst[base + i * step] = ((a / div) shl 24) or ((rr / div) shl 16) or ((gg / div) shl 8) or (bb / div)
                    val out = src[base + (i - r).coerceIn(0, len - 1) * step]
                    val inn = src[base + (i + r + 1).coerceIn(0, len - 1) * step]
                    a += (inn ushr 24) - (out ushr 24)
                    rr += ((inn shr 16) and 255) - ((out shr 16) and 255)
                    gg += ((inn shr 8) and 255) - ((out shr 8) and 255)
                    bb += (inn and 255) - (out and 255)
                }
            }
        }
        pass(px, tmp, w, h, 1, w)   // rows
        pass(tmp, px, h, w, w, 1)   // columns
    }
}
