package com.iosmaps.rea

import android.content.Context
import android.os.Debug
import android.os.Handler
import android.os.Looper
import java.io.File
import java.util.concurrent.Executors
import java.util.zip.GZIPOutputStream

/**
 * MethodTrace — Java/Kotlin method sampling of THIS app (Android's built-in Debug.startMethodTracingSampling, API 21+).
 * Why: ProfilingManager system traces are rate-limited and redacted; on redroid the redactor drops every app section
 * (2026-12-01, PID-namespace mismatch). Method sampling runs inside the app, has no system rate limit and no redaction,
 * and shows which functions each thread (main = UI) spent time in.
 * Flow: start(context, reason, ms) -> samples every LiveTune.methodTraceIntervalUs into cacheDir/iosmaps-method-<ts>.trace,
 * stops after ms on the main looper, gzips and POSTs via AppTrace.post (box /vol-upload/upload). Kept on failed upload.
 * Observability: DiagLog "methodtrace start/stop/upload ...". One capture at a time.
 */
internal object MethodTrace {
    private val worker by lazy { Executors.newSingleThreadExecutor { r -> Thread(r, "methodtrace").apply { isDaemon = true } } }
    @Volatile private var running = false

    fun start(context: Context, reason: String, ms: Long = LiveTune.methodTraceMs, intervalUs: Int = LiveTune.methodTraceIntervalUs) {
        if (!DiagLog.enabled || running || ms <= 0) return // off unless LiveTune.methodTraceMs > 0 (sampling stalls all threads)
        val app = context.applicationContext
        val file = File(app.cacheDir, "iosmaps-method-${System.currentTimeMillis()}.trace")
        running = true
        // Off the main thread: starting ART sampling suspends all threads and can wait for a GC; on redroid that
        // blocked onCreate for 38 s (2026-12-01). The stop is scheduled only once the start has really happened.
        worker.execute {
            try {
                Debug.startMethodTracingSampling(file.absolutePath, LiveTune.methodTraceBufMb * 1024 * 1024, intervalUs)
                DiagLog.post("methodtrace start reason=$reason ms=$ms intervalUs=$intervalUs file=${file.name}")
                Handler(Looper.getMainLooper()).postDelayed({ stop(app, file) }, ms)
            } catch (t: Throwable) {
                running = false
                DiagLog.post("methodtrace start failed: ${t.javaClass.simpleName} ${t.message}")
            }
        }
    }

    private fun stop(app: Context, file: File) {
        runCatching { Debug.stopMethodTracing() }.onFailure { DiagLog.post("methodtrace stop failed: ${it.javaClass.simpleName} ${it.message}") }
        running = false
        DiagLog.post("methodtrace stop bytes=${file.length()}")
        worker.execute {
            try {
                val gz = File(file.parentFile, file.name + ".gz.part").also { it.delete() }
                file.inputStream().use { i -> GZIPOutputStream(gz.outputStream()).use { o -> i.copyTo(o) } }
                file.delete()
                Outbox.add(app, gz, file.name + ".gz") // durable delivery (OutboxWorker)
            } catch (t: Throwable) { DiagLog.post("methodtrace upload failed: ${t.javaClass.simpleName} ${t.message}") }
        }
    }
}
