package com.iosmaps.rea

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.iosmaps.rea.coremap.BitmapDescriptorFactory
import com.iosmaps.rea.coremap.CoreMap
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.Marker
import com.iosmaps.rea.coremap.MarkerOptions

/**
 * RouteNotes: the stairs of a walk or a ride as on the iPhone (seen in the iOS 26 simulator, 2026-12-30).
 *  - routeNoteIcon: round icon on the route, 25 dp: dark rim, orange ring, white disc, a flight of stairs with an arrow (down or up).
 *  - tapped: the icon stands large above its place and a card "Stairs" says "This area has stairs going down." Title and words are Apple's.
 * Data: NativeCore.plannedRoutes "notes" (apple_planner.cpp). The card is the sheet of the station card (TransitSheet).
 */
/** kind: Apple's number: 1 stairs, 2 going up, 3 going down. */
data class RouteNote(val lat: Double, val lon: Double, val kind: Int, val title: String, val text: String)

/** The icons of one route on the map (ReaActivity.drawRoutes). Main thread. */
internal class RouteNoteMarkers(private val map: CoreMap, private val notes: List<RouteNote>, private val d: Float) {
    private val markers = ArrayList<Marker>()
    private var large: Marker? = null
    private var open: RouteNote? = null

    fun show() {
        if (markers.isEmpty()) notes.forEach { n -> markers += map.addMarker(MarkerOptions().position(LatLng(n.lat, n.lon)).anchor(0.5f, 0.5f).icon(BitmapDescriptorFactory.fromBitmap(noteIcon(n.kind, 25 * d))).title(n.title).zIndex(8f)).also { it.tag = n } }
    }

    /** Leaves out icons that would lie on one another at this zoom, and shows the tapped one large. */
    fun arrange(tapped: RouteNote?) {
        if (markers.isEmpty()) return
        if (tapped != open) {
            large?.remove(); large = null; open = tapped
            tapped?.takeIf { it in notes }?.let { n -> large = map.addMarker(MarkerOptions().position(LatLng(n.lat, n.lon)).anchor(0.5f, 1f).icon(BitmapDescriptorFactory.fromBitmap(noteBalloon(n.kind, d))).title(n.title).zIndex(12f)).also { it.tag = n } }
        }
        val projection = map.projection; val room = 27 * d
        val taken = ArrayList<android.graphics.Point>()
        markers.forEachIndexed { i, m ->
            val p = projection.toScreenLocation(m.position)
            val free = notes[i] != open && taken.none { kotlin.math.hypot((it.x - p.x).toFloat(), (it.y - p.y).toFloat()) < room }
            if (free) taken += p
            if (m.isVisible != free) m.isVisible = free
        }
    }

    /** Where the icons stand now, for what must not lie on them. */
    fun places(): List<LatLng> = markers.filter { it.isVisible }.map { it.position }

    fun hide() { markers.forEach { it.remove() }; markers.clear(); large?.remove(); large = null; open = null }
}

private const val RIM = 0xFF555555.toInt()

private fun noteIcon(kind: Int, size: Float): Bitmap {
    val px = kotlin.math.ceil(size).toInt()
    return Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888).also { b -> b.density = Bitmap.DENSITY_NONE; drawNote(Canvas(b), kind, px / 2f, px / 2f, px / 2f, rim = true) }
}

/** The tapped icon: white disc with a dark rim, a point at the bottom that touches the place. */
private fun noteBalloon(kind: Int, d: Float): Bitmap {
    val r = 31 * d; val w = kotlin.math.ceil(2 * r).toInt(); val h = kotlin.math.ceil(2 * r + 8 * d).toInt()
    return Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888).also { b ->
        b.density = Bitmap.DENSITY_NONE
        val c = Canvas(b); val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.color = RIM
        c.drawPath(Path().apply { moveTo(r - 10 * d, 2 * r - 3 * d); quadTo(r - 3 * d, 2 * r + 1 * d, r, h.toFloat()); quadTo(r + 3 * d, 2 * r + 1 * d, r + 10 * d, 2 * r - 3 * d); close() }, paint)
        c.drawCircle(r, r, r, paint)
        paint.color = 0xFFFFFFFF.toInt(); c.drawCircle(r, r, r - 1.6f * d, paint)
        drawNote(c, kind, r, r, 26.5f * d, rim = false)
    }
}

/** Orange ring, white disc, the stairs. Proportions measured on the iPhone's picture. */
private fun drawNote(c: Canvas, kind: Int, x: Float, y: Float, r: Float, rim: Boolean) {
    val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    if (rim) { paint.color = RIM; c.drawCircle(x, y, r, paint) }
    val ring = if (rim) r * 0.92f else r
    paint.color = 0xFFFFAE00.toInt(); c.drawCircle(x, y, ring, paint)
    paint.color = 0xFFFFFFFF.toInt(); c.drawCircle(x, y, if (rim) r * 0.78f else r * 0.85f, paint)
    val s = if (rim) 2 * r else 1.85f * r; val left = x - s / 2; val top = y - s / 2
    fun path(vararg v: Float, close: Boolean = false) = Path().apply { for (i in v.indices step 2) { val px = left + v[i] * s; val py = top + v[i + 1] * s; if (i == 0) moveTo(px, py) else lineTo(px, py) }; if (close) this.close() }
    paint.color = 0xFF4A4A4A.toInt()
    val pen = Paint(paint).apply { style = Paint.Style.STROKE; strokeWidth = 0.072f * s; strokeJoin = Paint.Join.ROUND; strokeCap = Paint.Cap.ROUND }
    when (kind) {
        2 -> {
            c.drawPath(path(0.32f, 0.737f, 0.446f, 0.737f, 0.446f, 0.55f, 0.632f, 0.55f, 0.632f, 0.363f, 0.76f, 0.363f), pen)
            c.drawPath(path(0.265f, 0.48f, 0.42f, 0.33f), Paint(pen).apply { strokeCap = Paint.Cap.BUTT })
            c.drawPath(path(0.495f, 0.257f, 0.465f, 0.44f, 0.30f, 0.29f, close = true), paint)
        }
        3 -> {
            c.drawPath(path(0.235f, 0.357f, 0.367f, 0.357f, 0.367f, 0.55f, 0.55f, 0.55f, 0.55f, 0.742f, 0.685f, 0.742f), pen)
            c.drawPath(path(0.505f, 0.275f, 0.675f, 0.435f), Paint(pen).apply { strokeCap = Paint.Cap.BUTT })
            c.drawPath(path(0.747f, 0.506f, 0.717f, 0.31f, 0.555f, 0.48f, close = true), paint)
        }
        else -> c.drawPath(path(0.275f, 0.31f, 0.408f, 0.31f, 0.408f, 0.5f, 0.592f, 0.5f, 0.592f, 0.69f, 0.725f, 0.69f), pen)
    }
}

/** routeNoteCard: "Stairs" and X, one row on grey: the icon and Apple's sentence. */
@Composable
internal fun RouteNoteSheet(note: RouteNote, onDismiss: () -> Unit) = TransitSheet(fullHeight = false, onDismiss = onDismiss) { close ->
    val d = LocalDensity.current.density
    val icon = remember(note.kind, d) { noteIcon(note.kind, 28 * d).asImageBitmap() }
    Row(Modifier.fillMaxWidth().padding(start = 20.dp, end = 16.dp, top = 18.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(note.title, Modifier.weight(1f), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
        CloseX(close)
    }
    Row(Modifier.padding(horizontal = 16.dp).padding(bottom = 8.dp).fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(MapsAppearance.foreground.copy(alpha = 0.06f)).padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
        Image(icon, null, Modifier.size(28.dp))
        BasicText(note.text, Modifier.padding(start = 10.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
    }
}
