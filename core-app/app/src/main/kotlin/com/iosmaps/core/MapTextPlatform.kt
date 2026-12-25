package com.iosmaps.core
import android.content.res.AssetManager
import android.graphics.Color
import android.graphics.Paint
import android.os.Looper
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Purpose: Android shaping and bitmap ownership, separate from native frame-owned glyph residency.
 * Invocation: startup/tile/raster workers. Contract: Android12+ exposes real glyph IDs and fallback fonts;
 * direct metadata crosses JNI once, with no managed run handle. Source tiles never retain word pixels.
 * Visual: shared glyph coverage/SDF, original colour glyphs and separate Apple artwork.
 * Verification: Actions platform contract and road/place/POI/shield tour; no UI-thread text work. */
internal object MapTextPlatform {
    @Volatile private lateinit var book: LabelAppearanceBook
    private fun worker() { check(Looper.myLooper()!=Looper.getMainLooper()) { "text work on UI thread" } }
    /** Purpose: deliver the actual font/artwork startup exception through the existing automatic collector.
     * Invocation: native load worker before service publication. Contract: bounded NativeCore.log output,
     * original exception is rethrown; no fallback font, swallowed failure or extra uploader/thread.
     * Verification: existing loader still owns failure; Actions startup and platform contract exercise boot. */
    @JvmStatic fun boot(assets: AssetManager): Int {
        worker()
        try {
            book=LabelAppearanceBook(assets);CoreArtwork.initialize(assets);CoreShields.initialize(assets)
            return book.styleCount
        } catch(failure: Exception) {
            NativeCore.log("text assets initialization failed: ${failure.stackTraceToString()}")
            throw failure
        }
    }
    /** Source-kind boundary: POI categories retain their matching style and original attributes.
     * Invocation: shared native look-cache miss. Contract: no density or city-rank substitution for POIs.
     * Verification: platform POI/base-style sizes and actual per-class presented appearance receipts. */
    @JvmStatic fun appearance(style: Int,attrs: IntArray,type: Int,rank: Int,kind: Int = 0): ByteBuffer {
        worker();return book.resolve(style,attrs,type,rank,kind == 4)
    }
    /** POI caption ink sources from the icon (VectorKit iconPackColor); [source5, source6] ARGB, 0 = none. */
    @JvmStatic fun iconTextColours(type: Int): IntArray { worker();return CoreArtwork.textColours(type) }
    @JvmStatic fun shieldStyle(payload: String): ByteBuffer? { worker();return CoreShields.recipe(payload) }
    /** A transit line badge as premultiplied pixels (width, height, then RGBA); null = no Apple art for this type. */
    @JvmStatic fun transitBadge(payload: String,argb: Int,density: Float): ByteBuffer? { worker();return CoreShields.transitBadge(payload,argb,density) }
    /** Purpose: shape once per live font/width/case/tracking-bucket key; metadata only.
     * Invocation: tile workers. Contract: 32px shaping size; SF optical size = source point bucket (VectorKit
     * fontForKey opsz = key size); source-point optical tracking exactly once in Paint; integer neighbours are
     * interpolated by the renderer without platform work on zoom.
     * "uppercase" (Apple PID111, LabelTextStyleGroup +0x6d) = full CAPITALS: Label::debugString calls it "/up"; small caps are
     * another switch (PID117, +0x70, "/sc"), which street and area names do not set. Corrected 2026-12-24 (owner "st nam hard to
     * see"): small caps made them a quarter too small. iOS shot sim-art/50787579888 z17: PARK SLOPE is 12.7 pt high = 18 pt
     * capitals of style 4944; GARFIELD PL fits capitals 9 pt, weight 500, 0.6 pt spacing (PID119). Test: TextContractTest. */
    /** expansion (Apple PID119, points) and lineFactor (PID402 x 0.01, 0 = none): globe continent/ocean captions, item 8c. */
    @JvmStatic fun shape(font: Int,stretch: Float,source: String,uppercase: Boolean,pointBucket: Int=12,wrap: Int=0,
                         expansion: Float=0f,lineFactor: Float=0f): ByteBuffer? {
        worker();val text=if(uppercase) source.uppercase(java.util.Locale.ROOT) else source
        if(text.isEmpty()) return null
        val face=if(font>=10000) LabelAppearanceBook.Face(CoreShields.face(font),1f) else book.face(font,pointBucket)
        val paint=Paint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG).apply {
            typeface=face.typeface;textSize=32f;textScaleX=stretch;color=Color.WHITE
            letterSpacing=if(font>=10000) 0f else SfProTracking.em(pointBucket.toFloat())
        }
        // 32 shaping units = pointBucket points, so one point = 32 / pointBucket units (OURS: the optical bucket stands in for
        // VectorKit's fitted size).
        val unitsPerPoint=32f/pointBucket.coerceAtLeast(1)
        return PlatformGlyphs.shape(text,paint,wrap,expansion*unitsPerPoint,lineFactor,unitsPerPoint)
    }
    /** Raster-worker boundary: FILL bitmaps, no stroked halo or Java pixel-array copies.
     * Native locks both buffers, writes RG8 once, then closes the owner. Font/glyph identity owns the
     * raster independently of words. Verification: Actions bitmap/tour checks on every supported version. */
    @JvmStatic fun rasterGlyph(font: Int,glyph: Int,bucket: Int,stretch: Float,ss: Int,pad: Int): GlyphBitmap {
        worker()
        return PlatformGlyphs.raster(font,glyph,bucket,stretch,ss,pad)
    }
    /** Item 9: where an artwork's pixels are ("file x y w h advance left top"); native text_engine.cpp decodes the sheet
     * once (AImageDecoder) and crops, so no Kotlin region decode per icon. Null = unusable size (same rule as raster). */
    @JvmStatic fun artworkSource(font: Int,kind: Int): String? {
        worker();require(kind==1||kind==2)
        val m=if(kind==1) CoreArtwork.measure(font) else CoreShields.measure(font)
        val w=m[3].toInt();val h=m[4].toInt()
        if(w<=0||h<=0||w>1022||h>1022) return null
        val r=if(kind==1) CoreArtwork.source(font) else CoreShields.source(font)
        return "$r ${m[0]} ${m[1]} ${m[2]}"
    }
    /** Separate immutable Apple artwork. Invocation: tile-worker artwork miss.
     * Contract: WORD header/cuts then straight RGBA; no text pixels. Verification: Actions asset/crop gate. */
    @JvmStatic fun raster(font: Int,stretch: Float,source: String,kind: Int,uppercase: Boolean=false): ByteBuffer? {
        worker();require(kind==1||kind==2)
        val m=if(kind==1) CoreArtwork.measure(font) else CoreShields.measure(font)
        val w=m[3].toInt();val h=m[4].toInt()
        if(w<=0||h<=0||w>1022||h>1022) return null
        val bytes=if(kind==1) CoreArtwork.pixels(font) else CoreShields.pixels(font)
        require(bytes.size==w*h*4)
        return ByteBuffer.allocateDirect(40+bytes.size).order(ByteOrder.LITTLE_ENDIAN).apply {
            putInt(0x44524f57);putInt(w);putInt(h);putInt(4)
            putFloat(m[0]);putFloat(m[1]);putFloat(m[2]);putInt(2)
            putFloat(0f);putFloat(m[0]);put(bytes);flip()
        }
    }
}
