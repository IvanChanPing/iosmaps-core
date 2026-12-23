package com.iosmaps.rea

import java.io.ByteArrayOutputStream

/** Minimal protobuf writer / reader (wire types 0 varint, 1 fixed64, 2 length-delimited, 5 fixed32) for Apple's iOS
 *  dispatcher requests. Used by AirportVenueSearch (airport lists) and IosPlaceSearch (place card). */
internal class PW {
    private val o = ByteArrayOutputStream()
    fun bytes(): ByteArray = o.toByteArray()
    private fun varint(v: Long) { var x = v; while (x and 0x7FL.inv() != 0L) { o.write(((x and 0x7F) or 0x80).toInt()); x = x ushr 7 }; o.write(x.toInt()) }
    private fun tag(f: Int, w: Int) = varint(((f shl 3) or w).toLong())
    fun u(f: Int, v: Long) { tag(f, 0); varint(v) }
    fun d(f: Int, v: Double) { tag(f, 1); val bits = java.lang.Double.doubleToLongBits(v); for (i in 0 until 8) o.write(((bits ushr (8 * i)) and 0xFF).toInt()) }
    fun s(f: Int, v: String) = raw(f, v.toByteArray())
    private fun raw(f: Int, v: ByteArray) { tag(f, 2); varint(v.size.toLong()); o.write(v) }
    fun msg(f: Int, block: PW.() -> Unit) = raw(f, PW().apply(block).bytes())
}

internal class PR(val b: ByteArray, var p: Int = 0, val end: Int = b.size) {
    fun varint(): Long { var r = 0L; var s = 0; while (true) { val x = b[p++].toInt() and 0xFF; r = r or ((x and 0x7F).toLong() shl s); if (x and 0x80 == 0) return r; s += 7 } }
    fun f64(): Double { var v = 0L; for (i in 0 until 8) v = v or ((b[p + i].toLong() and 0xFF) shl (8 * i)); p += 8; return java.lang.Double.longBitsToDouble(v) }
    fun f32(): Float { var v = 0; for (i in 0 until 4) v = v or ((b[p + i].toInt() and 0xFF) shl (8 * i)); p += 4; return java.lang.Float.intBitsToFloat(v) }
    fun sub(): PR { val n = varint().toInt(); val r = PR(b, p, p + n); p += n; return r }
    fun str(): String { val n = varint().toInt(); val s = String(b, p, n, Charsets.UTF_8); p += n; return s }
    fun skip(w: Int) { when (w) { 0 -> varint(); 1 -> p += 8; 2 -> { val n = varint().toInt(); p += n }; 5 -> p += 4; else -> throw IllegalStateException("wire $w") } }
    /** Walks fields; [h] consumes the field and returns true, or returns false to have it skipped. */
    fun each(h: (Int, Int, PR) -> Boolean) {
        while (p < end) { val t = varint().toInt(); val f = t ushr 3; val w = t and 7; if (!h(f, w, this)) skip(w) }
    }
}
