package com.iosmaps.rea

import android.content.res.Resources
import android.graphics.Bitmap
import android.graphics.BitmapFactory

/**
 * The coloured disc with its white picture for the pin of a tapped place, large: assets/pins/<type>.webp, [PX] px wide. Drawn from Apple's own icon
 * packs (Default_Icons-30749/30752) with the biggest picture in them (60 px; the icons on the map use the 17 px one) by tools-notes/pin-discs/sharp.py.
 * index.txt: one line per iOS place type and per ios_poi_* file name, then the file that shows it. Worker threads only (reads files).
 */
internal object PinDiscs {
    const val PX = 240f
    private var index: Map<String, String>? = null

    /**
     * The soft shadow under a pin's head; 0,0 = middle of the head, dp. From Apple's icon pack (Default_Icons-30752, style 10, size step 8 = the 60 pt disc with
     * the pin's colours): the disc's own shape 8 pt lower, blur 12 (= sigma 6; Android's radius = (sigma - .5) / .57735), colour 51,39,34 at 40 %.
     */
    fun shadow(c: android.graphics.Canvas) = c.drawCircle(0f, 8f, 30f, android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
        color = 0x66332722; maskFilter = android.graphics.BlurMaskFilter(10.4f, android.graphics.BlurMaskFilter.Blur.NORMAL) })

    /** Home or Work with a [rim] wide white edge: Apple's house (type 346) or case (347), or only their colour as a dot. Any thread. */
    fun saved(res: Resources, slot: String, px: Int, rim: Float, picture: Boolean): Bitmap {
        val bmp = Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888)
        val c = android.graphics.Canvas(bmp); val r = px / 2f
        val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG or android.graphics.Paint.FILTER_BITMAP_FLAG)
        if (rim > 0f) { paint.color = android.graphics.Color.WHITE; c.drawCircle(r, r, r, paint) }
        val disc = file(res, if (slot == "work") "347" else "346")
        if (picture && disc != null) {
            // Halved step by step: one jump from 240 px to an icon's size would leave jagged edges.
            var small: Bitmap = disc
            while (small.width >= 4 * (r - rim)) small = Bitmap.createScaledBitmap(small, small.width / 2, small.height / 2, true)
            c.drawBitmap(small, null, android.graphics.RectF(rim, rim, px - rim, px - rim), paint)
        } else { paint.color = if (slot == "work") 0xFF7B5844.toInt() else 0xFF059FB9.toInt(); c.drawCircle(r, r, r - rim, paint) }
        return bmp
    }

    /** "home" or "work" when [place] is the saved one opened from its icon on the map, else null. */
    fun slotOf(place: PlaceResult): String? = when {
        place.name == "Home" && place.id == HomeWorkPlaces.home?.id -> "home"
        place.name == "Work" && place.id == HomeWorkPlaces.work?.id -> "work"
        else -> null
    }

    /** [glyph]: what placeGlyph picked for the lists; [poiType]: Apple's own kind, which also knows pictures the lists have no file for. */
    @Synchronized
    fun of(res: Resources, glyph: Int, poiType: Int?): Bitmap? = try {
        val files = index ?: res.assets.open("pins/index.txt").bufferedReader().useLines { lines ->
            lines.filter { ' ' in it }.associate { it.substringBefore(' ') to it.substringAfter(' ') } }.also { index = it }
        val name = poiType?.let { files[it.toString()] } ?: files[res.getResourceEntryName(glyph).removePrefix("ios_poi_")]
        name?.let { file(res, it) }
    } catch (e: Exception) { DiagLog.post("pin disc list failed ${e.javaClass.simpleName} ${e.message?.take(80)}"); null }

    private fun file(res: Resources, name: String): Bitmap? = try { res.assets.open("pins/$name.webp").use { BitmapFactory.decodeStream(it) } }
        catch (e: Exception) { DiagLog.post("pin disc $name failed ${e.javaClass.simpleName} ${e.message?.take(80)}"); null }
}
