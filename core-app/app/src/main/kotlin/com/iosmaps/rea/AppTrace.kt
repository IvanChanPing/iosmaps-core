package com.iosmaps.rea

import com.iosmaps.core.BuildConfig

import android.content.Context
import android.os.Build
import android.os.ProfilingResult
import androidx.core.os.BufferFillPolicy
import androidx.core.os.SystemTraceRequestBuilder
import androidx.core.os.requestProfiling
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors
import java.util.zip.GZIPOutputStream

/**
 * AppTrace — in-app full system trace (user 2026-12-01: "something people built that does it all at once",
 * instead of adding one timer per feature).
 *
 * What: Android 15+ ProfilingManager via androidx.core (`requestProfiling` + `SystemTraceRequestBuilder`,
 * androidx.core 1.15.0+, docs: developer.android.com/topic/performance/tracing/profiling-manager/how-to-capture)
 * records a Perfetto system trace of THIS app — every thread (main, RenderThread, Google Nav SDK, GC, binder) —
 * with no computer, Quick Settings tile or developer setting. The result file (in the app's data dir) is gzipped
 * and POSTed to the box upload server (Caddy /agent-upload/upload -> /tmp/agent-uploads), where it is read with
 * Perfetto's trace_processor.
 * Invocation: MainActivity.onCreate -> start(); each finished trace immediately requests the next one, so a whole
 * session is covered back-to-back until Android's rate limiter refuses (logged as "apptrace error code=...").
 * Contract: DIAG builds only (DiagLog.enabled), API 35+ only, one request in flight; all work on one background thread.
 * Observability: DiagLog lines "apptrace request/result/upload ..." (auto-uploaded to imelog).
 * Status: compile-only until a device run shows "apptrace upload ok".
 */
internal object AppTrace {
    // Box HC volume intake (Caddy @volUpload -> upload_server.py :8080 -> /mnt/HC_Volume_105518598/uploads).
    // Not /agent-upload: that one writes to the root disk and returns 503 while root >= 92% (2026-12-01).
    private val UPLOAD_URL = BuildConfig.BOX_BASE + "/vol-upload/upload"
    private val worker by lazy { Executors.newSingleThreadExecutor { r -> Thread(r, "apptrace").apply { isDaemon = true } } }
    @Volatile private var inFlight = false
    @Volatile private var count = 0

    fun start(context: Context, reason: String) {
        if (!DiagLog.enabled || Build.VERSION.SDK_INT < 35 || inFlight) return
        val app = context.applicationContext
        inFlight = true
        val n = ++count
        worker.execute {
            registerGlobal(app) // late results (after process death) go to the outbox too
            try {
                val request = SystemTraceRequestBuilder()
                    .setDurationMs(LiveTune.appTraceMs)
                    .setBufferSizeKb(LiveTune.appTraceKb)
                    .setBufferFillPolicy(BufferFillPolicy.RING_BUFFER)
                    .setTag("iosmaps$n")
                    .build()
                DiagLog.post("apptrace request #$n reason=$reason ms=${LiveTune.appTraceMs} kb=${LiveTune.appTraceKb}")
                requestProfiling(app, request, worker) { r -> onResult(app, n, r) }
            } catch (t: Throwable) {
                inFlight = false
                DiagLog.post("apptrace request #$n failed: ${t.javaClass.simpleName} ${t.message}")
            }
        }
    }

    private fun onResult(app: Context, n: Int, r: ProfilingResult) {
        inFlight = false
        if (r.errorCode != ProfilingResult.ERROR_NONE) {
            DiagLog.post("apptrace error #$n code=${r.errorCode} msg=${r.errorMessage}") // e.g. rate limit: chain stops here
            return
        }
        val path = r.resultFilePath
        DiagLog.post("apptrace result #$n file=${path?.substringAfterLast('/')} bytes=${path?.let { File(it).length() }}")
        if (LiveTune.appTraceChain) start(app, "chain after #$n") // keep covering the session back-to-back
        if (path != null) upload(app, n, File(path))
    }

    private fun upload(app: Context, n: Int, src: File) {
        try {
            if (!src.exists()) { DiagLog.post("apptrace #$n result ${src.name} already handled"); return } // delivered twice (own callback + global listener)
            val name = "iosmaps-${System.currentTimeMillis()}-$n.perfetto-trace.gz"
            val gz = File(app.cacheDir, "$name.part")
            src.inputStream().use { i -> GZIPOutputStream(gz.outputStream()).use { o -> i.copyTo(o) } }
            src.delete() // the .gz now holds the trace
            Outbox.add(app, gz, name) // durable: delivered by OutboxWorker, deleted only after a matching receipt
        } catch (t: Throwable) {
            DiagLog.post("apptrace #$n gzip/outbox failed: ${t.javaClass.simpleName} ${t.message}")
        }
    }

    /** Results delivered after this process died/restarted arrive here (ProfilingManager.registerForAllProfilingResults, API 35). */
    @Volatile private var globalRegistered = false
    private fun registerGlobal(app: Context) {
        if (globalRegistered || Build.VERSION.SDK_INT < 35) return
        globalRegistered = true
        app.getSystemService(android.os.ProfilingManager::class.java)?.registerForAllProfilingResults(worker) { r ->
            DiagLog.post("apptrace global result code=${r.errorCode} tag=${r.tag} file=${r.resultFilePath?.substringAfterLast('/')}")
            if (r.errorCode == ProfilingResult.ERROR_NONE) r.resultFilePath?.let { upload(app, 0, File(it)) }
        }
    }
}
