package com.iosmaps.rea

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.iosmaps.core.NativeCore
import java.io.File
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.zip.GZIPInputStream
import kotlin.concurrent.thread

/**
 * OfflineMaps — map areas kept on the phone (owner list row 34, 2026-12-25), shown by OfflinePage in ProfileSheet.kt: Profile > Offline Maps.
 * Apple's own offline service, as iOS asks it (GeoServices 24B156 batchesForRegion, no key): [offer] asks which pieces the area on the screen
 * needs and how big they are, [download] fetches them, navcam/src/offline.rs checks and keeps them, and the map core reads its tiles from there
 * when there is no network (core.cpp fromPhone). Its places are searched when Apple can't be reached (AppleSearch.onPhone). The same map kinds as online except satellite, lanes and crosswalks, which Apple leaves out.
 *
 * The area is written down before its first piece, so a download that stopped (app closed, no network) shows as "Not finished" and goes on with
 * [resume]: pieces that are there are not fetched again. The download runs while the app's process lives. Logs "offline ..." without the name or
 * the place. Status 2026-12-25: request and pieces checked on the build box with real data; page and download not seen on a phone yet.
 */
object OfflineMaps {
    private const val HOST = "https://gspe121-ssl.ls.apple.com"
    private const val UA = "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0"
    /** OURS: larger areas than this are refused, iOS has its own limit that we have not read. About 280 km high. */
    private const val MOST_DEGREES = 2.5

    data class Area(val number: Long, val name: String, val bytes: Long, val whole: Boolean)
    class Piece(val file: String, val path: String, val bytes: Long, val here: Boolean)
    class Offer(val name: String, val pieces: List<Piece>) { val bytes = pieces.filterNot { it.here }.sumOf { it.bytes } }
    data class Progress(val number: Long, val done: Long, val total: Long)

    var areas by mutableStateOf<List<Area>>(emptyList()); private set
    /** What the area on the screen would cost; null = not asked yet. */
    var offered by mutableStateOf<Offer?>(null); private set
    var asking by mutableStateOf(false); private set
    var progress by mutableStateOf<Progress?>(null); private set
    var message by mutableStateOf<String?>(null); private set
    @Volatile private var stop = false

    fun folder(c: Context) = File(c.filesDir, "offline")

    fun refresh() { thread(name = "offline-list") { readAreas() } }
    private fun readAreas() {
        areas = NativeCore.offlineAreas()?.decodeToString().orEmpty().lines().mapNotNull { l ->
            val f = l.split('\t', limit = 4)
            if (f.size < 4) null else Area(f[0].toLongOrNull() ?: return@mapNotNull null, f[3], f[1].toLongOrNull() ?: 0, f[2] == "1")
        }
    }
    fun clearOffer() { offered = null; message = null }

    /** Asks for the area on the screen: its pieces, their size, and a name for it. */
    fun offer(c: Context) {
        if (asking) return
        val r = PlaceSearch.viewport()
        message = when {
            r == null -> "The map isn't ready yet."
            r.north - r.south > MOST_DEGREES || r.east - r.west > MOST_DEGREES * 1.6 || r.east <= r.west -> "This area is too large. Zoom in on the map and try again."
            else -> null
        }
        if (r == null || message != null) return
        asking = true; offered = null
        val app = c.applicationContext
        thread(name = "offline-offer") {
            try {
                val request = NativeCore.offlineRequest(r.south, r.west, r.north, r.east) ?: error("no request")
                val answer = open("/api/batchesForRegion", request).use { it.readBytes() }
                val pieces = NativeCore.offlinePlan(answer)?.decodeToString().orEmpty().lines().mapNotNull { l ->
                    val f = l.split('\t')
                    if (f.size < 4) null else Piece(f[0], f[1], f[2].toLongOrNull() ?: 0, f[3] == "1")
                }
                DiagLog.post("offline offer pieces=${pieces.size} missing=${pieces.count { !it.here }} answer=${answer.size} B")
                if (pieces.isEmpty()) message = "Apple has no offline map for this area." else offered = Offer(nameOf(app, r), pieces)
            } catch (e: Exception) { failed("offer", e) } finally { asking = false }
        }
    }

    private fun nameOf(app: Context, r: AppleSearch.Region): String = try {
        @Suppress("DEPRECATION")
        val a = android.location.Geocoder(app, java.util.Locale.getDefault()).getFromLocation((r.south + r.north) / 2, (r.west + r.east) / 2, 1)?.firstOrNull()
        a?.locality ?: a?.subAdminArea ?: a?.adminArea
    } catch (e: java.io.IOException) { DiagLog.post("offline name failed ${e.javaClass.simpleName}"); null } ?: "Map Area"

    fun download(c: Context, o: Offer) {
        if (progress != null) return
        val dir = folder(c)
        if (dir.usableSpace < o.bytes * 3 / 2) { message = "There isn't enough free space on this phone."; return }
        val number = System.currentTimeMillis()
        progress = Progress(number, 0, o.bytes); offered = null; message = null
        thread(name = "offline-download") {
            if (NativeCore.offlineAreaSave(number, (listOf(o.name) + o.pieces.map { it.file }).joinToString("\n").toByteArray())) fetch(dir, number, o.pieces.filterNot { it.here })
            else { message = "The area could not be saved."; DiagLog.post("offline area not saved"); progress = null }
        }
    }

    /** Fetches what an unfinished area still misses. The path of a piece follows from its file name "<layer>-<version>-<id>.cpio". */
    fun resume(c: Context, area: Area) {
        if (progress != null) return
        val dir = folder(c)
        progress = Progress(area.number, 0, 0); message = null
        thread(name = "offline-download") {
            val missing = try { File(dir, "${area.number}.area").readLines().drop(1).filter { it.isNotBlank() && !File(dir, it).exists() } }
                catch (e: java.io.IOException) { failed("resume", e); progress = null; return@thread }
            fetch(dir, area.number, missing.mapNotNull { f ->
                val p = f.removeSuffix(".cpio").split('-', limit = 3)
                if (p.size < 3) null else Piece(f, "/api/b/${p[0]}/${p[1]}/${p[2]}", 0, false)
            })
        }
    }
    fun cancel() { stop = true }

    private fun fetch(dir: File, number: Long, pieces: List<Piece>) {
        stop = false
        val total = pieces.sumOf { it.bytes }; var done = 0L; var got = 0; val t0 = System.nanoTime()
        try {
            for (p in pieces) {
                if (stop) break
                val part = File(dir, "${p.file}.part")
                val packed = Counted(open(p.path, null)) { n ->   // counts the bytes that come in, before they are unpacked
                    if (stop) throw Stopped()
                    done += n
                    if (total > 0) progress = Progress(number, done.coerceAtMost(total), total)
                }
                packed.use { raw -> part.outputStream().use { out -> unpacked(raw).copyTo(out, 1 shl 16) } }
                if (!NativeCore.offlineAdopt(p.file.toByteArray())) error("piece not whole")
                got++
            }
        } catch (e: Stopped) { DiagLog.post("offline download stopped by the user") }
        catch (e: Exception) { failed("download", e) }
        DiagLog.post("offline download pieces=$got/${pieces.size} bytes=$done s=${(System.nanoTime() - t0) / 1_000_000_000}")
        readAreas()
        progress = null
    }

    fun remove(area: Area) {
        if (progress != null) return
        thread(name = "offline-remove") {
            if (!NativeCore.offlineAreaRemove(area.number)) message = "The area could not be deleted."
            DiagLog.post("offline area removed")
            readAreas()
        }
    }

    private fun failed(what: String, e: Exception) {
        DiagLog.post("offline $what failed ${e.javaClass.simpleName} ${e.message?.take(80)}")
        message = when (e) {
            is Refused -> if (e.code == 404 || e.code == 410) "Apple has a newer map now. Delete this area and download it again." else "Apple's map server refused the download (${e.code})."
            is java.io.IOException -> "No connection. Check the internet and try again."
            else -> "The download didn't work. Try again."
        }
    }

    private class Stopped : java.io.IOException()
    private class Refused(val code: Int) : java.io.IOException("http $code")
    private class Counted(private val s: InputStream, private val more: (Int) -> Unit) : InputStream() {
        override fun read(): Int = s.read().also { if (it >= 0) more(1) }
        override fun read(b: ByteArray, off: Int, len: Int): Int = s.read(b, off, len).also { if (it > 0) more(it) }
        override fun close() = s.close()
    }
    /** Apple packs every piece with gzip; read from the first bytes, so an unpacked one works too. */
    private fun unpacked(raw: InputStream): InputStream {
        val s = java.io.BufferedInputStream(raw, 1 shl 16)
        s.mark(2)
        val gzip = s.read() == 0x1f && s.read() == 0x8b
        s.reset()
        return if (gzip) GZIPInputStream(s, 1 shl 16) else s
    }
    /** [body] null = GET. Asking for gzip ourselves keeps Android from unpacking it, so the progress counts what is really downloaded. */
    private fun open(path: String, body: ByteArray?): InputStream {
        val c = URL(HOST + path).openConnection() as HttpURLConnection
        c.connectTimeout = 15_000; c.readTimeout = 30_000
        c.setRequestProperty("User-Agent", UA)
        if (body == null) c.setRequestProperty("Accept-Encoding", "gzip")
        else {
            c.requestMethod = "POST"; c.doOutput = true
            c.setRequestProperty("Content-Type", "application/x-protobuf")
            c.outputStream.use { it.write(body) }
        }
        if (c.responseCode != 200) { val code = c.responseCode; c.disconnect(); throw Refused(code) }
        return c.inputStream
    }
}
