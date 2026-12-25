package com.iosmaps.core

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.SystemClock
import com.iosmaps.rea.flyover.AppleFlyoverSource
import com.iosmaps.rea.flyover.FlyoverRules
import com.iosmaps.rea.flyover.HwAtlasDecoder
import java.nio.ByteBuffer
import kotlin.concurrent.thread

/**
 * FlyoverLoader — downloads and decodes Apple Flyover tiles (style 98: photo-textured 3D mesh + vegetation splats) for the
 * native map, item 13c-S2 (owner 2026-12-17 "As well as col buildins in 3d an flyo"). No UI of its own: Flyover shows in
 * Satellite mode (the "Satellite" switch) when the map is tilted or turned with two fingers, from iOS zoom 13 down.
 *
 * WHY Kotlin: the fetch + decode is the old test app's phone-run code, copied verbatim into com.iosmaps.rea.flyover
 * (AppleFlyoverSource: Apple manifest, signed URLs, every height layer, raw + decoded-mesh disk caches, v1490 fallback;
 * R3dCodec: R3D mesh/splat decoder, byte-checked against the box decoder 2026-12-01; HwAtlasDecoder: hardware HEVC atlas
 * decode to Y + UV planes; FlyoverRules: format rules refreshed from the public repo). The native core plans and draws.
 *
 * FLOW: "flyover-plan" waits for the render thread's wanted list (NativeCore.flyoverAwaitPlan: stand-ins coarsest first,
 * then the view nearest the centre first) -> WORKERS threads take the best-ranked key not busy/delivered/recently failed ->
 * AppleFlyoverSource.loadTile (cancelled when the key leaves the plan) -> each layer's HEIC atlas decoded by the hardware
 * decoder (else BitmapFactory RGBA, as the old app) -> NativeCore.flyoverTile (queued for upload; retried while the upload
 * queue is full) or NativeCore.flyoverEmpty. A failed tile waits RETRY_MS before it is tried again (OURS).
 *
 * Logs (auto-uploaded through NativeCore.log, prefix "flyover"): one line per tile (ok/empty/FAILED with fetch, decode and
 * atlas timings), download stats every 5 s while tiles are wanted, plus AppleFlyoverSource's per-slice lines.
 * Status: compiled by CI only; on-phone behaviour UNVERIFIED.
 */
object FlyoverLoader {
    private const val WORKERS = 3              // OURS (old app: 6 threads, 2 active by default); fetches share 16 slots
    private const val RETRY_MS = 30_000L       // OURS: a failed tile is not retried for this long
    private const val HW_DECODERS = 3          // LiveFlyover TESTAPP_HW_DECODERS / HW_POOL_MAX defaults
    private data class Key(val z: Int, val x: Int, val y: Int)

    private val lock = Object()
    private var rank: Map<Key, Int> = emptyMap()        // latest plan: key -> position (lock)
    @Volatile private var wantedNow: Set<Key> = emptySet()
    private val busy = HashSet<Key>()                   // being loaded (lock)
    private val delivered = HashSet<Key>()              // handed to native while still in the plan (lock)
    private val failedAt = HashMap<Key, Long>()         // lock
    private var started = false
    private lateinit var source: AppleFlyoverSource

    /** Once per process, after NativeCore.start. Threads idle in native waits until a plan names tiles. */
    @Synchronized fun start(context: Context) {
        if (started) return
        started = true
        val app = context.applicationContext
        thread(name = "flyover-plan", isDaemon = true) {   // folders, HTTP client and rules off the UI thread
            FlyoverRules.refreshOnce(app.filesDir) { NativeCore.log("flyover rules: $it") }
            source = AppleFlyoverSource(app.cacheDir, 0.0) { NativeCore.log("flyover $it") }
            repeat(WORKERS) { i -> thread(name = "flyover-load-$i", isDaemon = true) { workLoop() } }
            source.dropReplaced()   // also when Flyover is not used in this run
            planLoop()
        }
    }

    /** The map update file was read again: old 3D versions leave the storage now. Background thread (FlyoverRules.onOpen). */
    fun dropReplaced() { if (::source.isInitialized) source.dropReplaced() }

    private fun planLoop() {
        var last = -1L
        var statsAt = 0L
        while (true) {
            val plan = try { NativeCore.flyoverAwaitPlan(last) } catch (t: Throwable) { NativeCore.log("flyover plan FAILED ${t.javaClass.simpleName}: ${t.message}"); return }
            if (plan.isNotEmpty() && plan[0] != last) {
                last = plan[0]
                val r = HashMap<Key, Int>(plan.size)
                for (i in 1 until plan.size) {
                    val p = plan[i]
                    r[Key((p ushr 56).toInt(), ((p ushr 28) and 0xfffffffL).toInt(), (p and 0xfffffffL).toInt())] = i
                }
                synchronized(lock) {
                    rank = r; wantedNow = r.keys
                    delivered.retainAll(r.keys)
                    lock.notifyAll()
                }
            }
            val now = SystemClock.uptimeMillis()
            if (wantedNow.isNotEmpty() && now - statsAt > 5000) {
                statsAt = now
                NativeCore.log("flyover dl wanted=${wantedNow.size} ${source.statsLine()}")
            }
        }
    }

    private fun next(): Key = synchronized(lock) {
        while (true) {
            val now = SystemClock.uptimeMillis()
            var best: Key? = null
            var bestRank = Int.MAX_VALUE
            for ((k, r) in rank) {
                if (r >= bestRank || k in busy || k in delivered) continue
                val failed = failedAt[k]
                if (failed != null && now - failed < RETRY_MS) continue
                best = k; bestRank = r
            }
            if (best != null) { busy.add(best); return best }
            lock.wait(1000)
        }
        @Suppress("UNREACHABLE_CODE") error("unreachable")
    }

    private fun workLoop() {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND)
        while (true) {
            val k = next()
            var done = false
            try {
                done = load(k)
            } catch (t: Throwable) {
                NativeCore.log("flyover tile ${k.z}/${k.x}/${k.y} FAILED ${t.javaClass.simpleName}: ${t.message?.take(160)}")
                synchronized(lock) { failedAt[k] = SystemClock.uptimeMillis() }
            } finally {
                synchronized(lock) { busy.remove(k); if (done) delivered.add(k); lock.notifyAll() }
            }
        }
    }

    private fun stillWanted(k: Key) = k in wantedNow

    /** True when native now owns the result (queued tile or empty mark). */
    private fun load(k: Key): Boolean {
        val t0 = SystemClock.uptimeMillis()
        val t = try {
            source.loadTile(k.z, k.x, k.y, null, null) { stillWanted(k) }
        } catch (_: AppleFlyoverSource.NoLongerWanted) { return false }
        if (t == null) {
            NativeCore.flyoverEmpty(k.z, k.x, k.y)
            NativeCore.log("flyover tile ${k.z}/${k.x}/${k.y} empty ${SystemClock.uptimeMillis() - t0}ms")
            return true
        }
        if (!stillWanted(k)) return false
        val th = SystemClock.uptimeMillis()
        val n = t.parts.size
        val verts = Array(n) { t.parts[it].verts }
        val counts = IntArray(n) { t.parts[it].count }
        val rgba = arrayOfNulls<ByteBuffer>(n)
        val yPlanes = arrayOfNulls<ByteBuffer>(n)
        val uvPlanes = arrayOfNulls<ByteBuffer>(n)
        val wh = IntArray(2 * n)
        val colour = FloatArray(6 * n)
        var hw = 0; var sw = 0
        for ((i, p) in t.parts.withIndex()) {
            if (!stillWanted(k)) return false
            val yuv = try { HwAtlasDecoder.decode(p.heic, HW_DECODERS, 1, HW_DECODERS, surface = false) } catch (e: RuntimeException) { null }
            if (yuv != null) {
                yPlanes[i] = yuv.y; uvPlanes[i] = yuv.uv
                wh[2 * i] = yuv.w; wh[2 * i + 1] = yuv.h
                // The approved old overlay colour: BT.601 limited range (LiveFlyover HW_COLOR_RANGE 0).
                val (m, range) = HwAtlasDecoder.matrix(false, 0)
                colour[6 * i] = range[0]; colour[6 * i + 1] = range[1]
                colour[6 * i + 2] = m[6]; colour[6 * i + 3] = -m[4]; colour[6 * i + 4] = -m[7]; colour[6 * i + 5] = m[5]
                hw++
            } else {
                val opts = BitmapFactory.Options().apply { inPreferredConfig = Bitmap.Config.ARGB_8888 }
                var bmp = BitmapFactory.decodeByteArray(p.heic, 0, p.heic.size, opts)
                    ?: error("HEIC atlas decode failed (${p.heic.size} B, hw: ${HwAtlasDecoder.lastFailure})")
                if (bmp.config != Bitmap.Config.ARGB_8888) bmp = bmp.copy(Bitmap.Config.ARGB_8888, false).also { bmp.recycle() }
                val buf = ByteBuffer.allocateDirect(bmp.width * bmp.height * 4)
                bmp.copyPixelsToBuffer(buf)   // RGBA byte order, full resolution
                buf.rewind()
                wh[2 * i] = bmp.width; wh[2 * i + 1] = bmp.height
                bmp.recycle()
                rgba[i] = buf
                sw++
            }
        }
        val heicMs = SystemClock.uptimeMillis() - th
        while (true) {
            when (NativeCore.flyoverTile(k.z, k.x, k.y, t.centreLat, t.centreLon, t.ground, verts, counts, rgba, yPlanes, uvPlanes, wh,
                                         colour, t.splats, t.splatVerts, t.splatGroups)) {
                1 -> {
                    NativeCore.log("flyover tile ${k.z}/${k.x}/${k.y} ok parts=$n hw=$hw sw=$sw verts=${counts.sum()} splatTris=${t.splatVerts / 3} " +
                        "layers=${t.layers} ground=${"%.1f".format(t.ground)} fetchMs=${t.fetchMs} decodeMs=${t.decodeMs} heicMs=$heicMs " +
                        "totalMs=${SystemClock.uptimeMillis() - t0} gaps=${t.gaps} fetch=[${t.fetchInfo}]")
                    return true
                }
                0 -> if (!stillWanted(k)) return false   // upload queue full: offer again while still wanted
                -1 -> return false
                else -> error("native rejected the tile (see ERROR flyover line)")
            }
        }
    }
}
