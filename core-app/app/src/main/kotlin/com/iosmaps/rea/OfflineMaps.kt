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
 * Apple's own offline service, as iOS asks it (GeoServices 24B156 batchesForRegion, no key): [offer] asks which pieces the chosen rectangle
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

    /** OURS: Apple says "periodically" and "in a while". */
    private const val UPDATE_DAYS = 7
    private const val UNUSED_DAYS = 90

    data class Area(val number: Long, val name: String, val bytes: Long, val whole: Boolean, val region: AppleSearch.Region? = null)
    class Piece(val file: String, val path: String, val bytes: Long, val here: Boolean)
    class Offer(val name: String, val region: AppleSearch.Region, val pieces: List<Piece>) { val bytes = pieces.filterNot { it.here }.sumOf { it.bytes } }
    data class Progress(val number: Long, val done: Long, val total: Long)

    var areas by mutableStateOf<List<Area>>(emptyList()); private set
    /** What the area on the screen would cost; null = not asked yet. */
    var offered by mutableStateOf<Offer?>(null); private set
    var asking by mutableStateOf(false); private set
    var progress by mutableStateOf<Progress?>(null); private set
    var message by mutableStateOf<String?>(null); private set
    @Volatile private var stop = false
    /** The rectangle over the map is open (OfflineAreaPicker). */
    var picking by mutableStateOf(false); private set
    @Volatile private var askedLast = 0
    @Volatile private var home: File? = null

    // Settings on the page, Apple's names and first values.
    var wifiOnly by mutableStateOf(true); private set
    var autoUpdate by mutableStateOf(true); private set
    var optimize by mutableStateOf(false); private set
    /** Tiles and places come from the areas even with internet; outside them the map still loads as usual. */
    var onlyOffline by mutableStateOf(false); private set
    private fun prefs(c: Context) = c.getSharedPreferences("offline_maps", Context.MODE_PRIVATE)
    fun set(c: Context, wifiOnly: Boolean = this.wifiOnly, autoUpdate: Boolean = this.autoUpdate, optimize: Boolean = this.optimize, onlyOffline: Boolean = this.onlyOffline) {
        this.wifiOnly = wifiOnly; this.autoUpdate = autoUpdate; this.optimize = optimize; this.onlyOffline = onlyOffline
        prefs(c).edit().putBoolean("wifi", wifiOnly).putBoolean("update", autoUpdate).putBoolean("optimize", optimize).putBoolean("only", onlyOffline).apply()
        NativeCore.offlineFirst(onlyOffline)
        DiagLog.post("offline settings wifiOnly=$wifiOnly update=$autoUpdate optimize=$optimize only=$onlyOffline")
    }

    /** App start: the settings, then in the background the areas that are due for a new version or were not used for long. */
    fun onOpen(c: Context) {
        if (home != null) return   // once per app start, not again when Android rebuilds the screen
        val app = c.applicationContext; val p = prefs(app); home = folder(app)
        wifiOnly = p.getBoolean("wifi", true); autoUpdate = p.getBoolean("update", true); optimize = p.getBoolean("optimize", false); onlyOffline = p.getBoolean("only", false)
        NativeCore.offlineFirst(onlyOffline)
        thread(name = "offline-open") {
            Thread.sleep(20_000)   // after the map itself has loaded; the core has read the folder by then
            readAreas()
            val now = System.currentTimeMillis(); val day = 86_400_000L
            for (a in areas) {
                if (optimize && now - p.getLong("used_${a.number}", a.number) > UNUSED_DAYS * day) { DiagLog.post("offline area not used for $UNUSED_DAYS days: removed"); NativeCore.offlineAreaRemove(a.number) }
                else if (autoUpdate && a.whole && now - a.number > UPDATE_DAYS * day && progress == null && !waitsForWifi(app)) renew(app, a)
            }
            readAreas()
        }
    }
    /** Leaving the app: the area under the map counts as used. */
    fun onLeave(c: Context) {
        if (areas.isEmpty()) return
        val v = PlaceSearch.viewport() ?: return
        for (a in areas) if (a.holds(v)) prefs(c).edit().putLong("used_${a.number}", System.currentTimeMillis()).apply()
    }
    private fun Area.holds(v: AppleSearch.Region) = region?.let { (v.south + v.north) / 2 in it.south..it.north && (v.west + v.east) / 2 in it.west..it.east } == true
    /** Only Use Offline Maps is on and the middle of the map lies in a finished area: search there first. */
    fun searchHere(v: AppleSearch.Region?) = onlyOffline && v != null && areas.any { it.whole && it.holds(v) }
    /** The rectangle the area was made with: line "@south,west,north,east" of its file. */
    private fun regionOf(dir: File, number: String): AppleSearch.Region? = try {
        File(dir, "$number.area").readLines().firstOrNull { it.startsWith("@") }?.drop(1)?.split(',')?.mapNotNull { it.toDoubleOrNull() }?.takeIf { it.size == 4 }
            ?.let { AppleSearch.Region(it[0], it[1], it[2], it[3]) }
    } catch (e: java.io.IOException) { DiagLog.post("offline area not readable ${e.javaClass.simpleName}"); null }
    /** Fetches the newest version beside the old one; the old one goes only when the new one is complete. */
    private fun renew(c: Context, a: Area) {
        val r = a.region ?: return
        try {
            val pieces = plan(r); val missing = pieces.filterNot { it.here }
            DiagLog.post("offline update pieces=${pieces.size} new=${missing.size}")
            if (pieces.isEmpty()) return
            val number = System.currentTimeMillis()
            if (!NativeCore.offlineAreaSave(number, areaFile(a.name, r, pieces))) return
            progress = Progress(number, 0, missing.sumOf { it.bytes })
            fetch(folder(c), number, missing)
            val done = areas.any { it.number == number && it.whole }
            prefs(c).edit().putLong("used_$number", prefs(c).getLong("used_${a.number}", a.number)).apply()
            NativeCore.offlineAreaRemove(if (done) a.number else number)
        } catch (e: Exception) { DiagLog.post("offline update failed ${e.javaClass.simpleName}") }
    }
    private fun waitsForWifi(c: Context) = wifiOnly && c.getSystemService(android.net.ConnectivityManager::class.java).isActiveNetworkMetered
    private fun areaFile(name: String, r: AppleSearch.Region, pieces: List<Piece>) =
        (listOf(name.replace('\n', ' '), "@${r.south},${r.west},${r.north},${r.east}") + pieces.map { it.file }).joinToString("\n").toByteArray()
    fun megabytes(bytes: Long): String = if (bytes < 1_000_000) "Less than 1 MB" else String.format(java.util.Locale.US, "%.1f MB", bytes / 1e6)

    fun startPicking() { clearOffer(); picking = true; DiagLog.post("offline picker open") }
    fun stopPicking() { picking = false; clearOffer() }
    fun say(text: String) { message = text }

    fun folder(c: Context) = File(c.filesDir, "offline")

    fun refresh() { thread(name = "offline-list") { readAreas() } }
    private fun readAreas() {
        areas = NativeCore.offlineAreas()?.decodeToString().orEmpty().lines().mapNotNull { l ->
            val f = l.split('\t', limit = 4)
            if (f.size < 4) null else Area(f[0].toLongOrNull() ?: return@mapNotNull null, f[3], f[1].toLongOrNull() ?: 0, f[2] == "1", home?.let { regionOf(it, f[0]) })
        }
    }
    fun clearOffer() { ++askedLast; offered = null; message = null; asking = false }

    /** Asks for the rectangle: its pieces, their size, and a name for it. Only the last question counts. */
    fun offer(c: Context, r: AppleSearch.Region) {
        clearOffer()
        if (r.north - r.south > MOST_DEGREES || r.east - r.west > MOST_DEGREES * 1.6) { message = "This area is too large. Make the frame smaller."; return }
        val mine = askedLast; asking = true
        val app = c.applicationContext
        thread(name = "offline-offer") {
            try {
                val pieces = plan(r)
                DiagLog.post("offline offer pieces=${pieces.size} missing=${pieces.count { !it.here }}")
                val o = if (pieces.isEmpty()) null else Offer(nameOf(app, r), r, pieces)
                if (mine == askedLast) { if (o == null) message = "Apple has no offline map for this area." else offered = o }
            } catch (e: Exception) { if (mine == askedLast) failed("offer", e) } finally { if (mine == askedLast) asking = false }
        }
    }
    private fun plan(r: AppleSearch.Region): List<Piece> {
        val request = NativeCore.offlineRequest(r.south, r.west, r.north, r.east) ?: error("no request")
        val answer = open("/api/batchesForRegion", request).use { it.readBytes() }
        return NativeCore.offlinePlan(answer)?.decodeToString().orEmpty().lines().mapNotNull { l ->
            val f = l.split('\t')
            if (f.size < 4) null else Piece(f[0], f[1], f[2].toLongOrNull() ?: 0, f[3] == "1")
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
        if (waitsForWifi(c)) { message = "Connect to Wi-Fi, or allow cellular in Offline Maps > Downloads."; return }
        val number = System.currentTimeMillis()
        progress = Progress(number, 0, o.bytes); stopPicking()
        thread(name = "offline-download") {
            if (NativeCore.offlineAreaSave(number, areaFile(o.name, o.region, o.pieces))) fetch(dir, number, o.pieces.filterNot { it.here })
            else { message = "The area could not be saved."; DiagLog.post("offline area not saved"); progress = null }
        }
    }

    /** Fetches what an unfinished area still misses. The path of a piece follows from its file name "<layer>-<version>-<id>.cpio". */
    fun resume(c: Context, area: Area) {
        if (progress != null) return
        if (waitsForWifi(c)) { message = "Connect to Wi-Fi, or change Downloads below."; return }
        val dir = folder(c)
        progress = Progress(area.number, 0, 0); message = null
        thread(name = "offline-download") {
            val missing = try { File(dir, "${area.number}.area").readLines().drop(1).filter { it.endsWith(".cpio") && !File(dir, it).exists() } }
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
