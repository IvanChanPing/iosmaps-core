package com.iosmaps.rea

import com.iosmaps.core.BuildConfig

import android.app.ActivityManager
import android.content.Context
import android.os.Build
import android.util.Log
import java.io.File
import java.io.FileOutputStream
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/**
 * CrashTrace (DBG, 2026-12-01: "crash when I exit nav" left no trace — DiagLog's queue dies with the process).
 * install(): (1) uploads last_crash.txt from a previous crash (full stack + the log lines that never got sent),
 * (2) uploads Android's own exit records for this app (ApplicationExitInfo, API 30+: reason/description per death),
 * (3) sets an uncaught-exception handler that writes the stack + unsent lines to last_crash.txt, tries an immediate
 * upload (max 2.5 s), then hands off to the previous handler so the system crash behaviour is unchanged.
 */
internal object CrashTrace {
    /** True when this app died from a native crash in the last 10 min: FlyoverTileOverlay then keeps HW_SURFACE off. */
    @Volatile var surfaceBlocked = false

    private val installed = AtomicBoolean(false)

    /** Purpose: recover retained native reports rejected by imelog's 128 KiB body limit.
     * Invocation: install enumerates exits before Flyover starts, then this single background capture runs.
     * Contract: API 31+, stream raw protobuf to private disk, sync, then reuse receipt-checked Outbox.
     * Per-exit queued markers follow durable handoff; old tombstone_sent_t is deliberately ignored.
     * Null/failed reads remain eligible on the next process start; no network or whole-report array here.
     * Verification: Kotlin syntax/source review only; retained-report/device recovery pending a build. */
    @android.annotation.TargetApi(31)
    private fun queueNativeReports(app: Context, exits: List<android.app.ApplicationExitInfo>) {
        val prefs = app.getSharedPreferences("crash_trace", Context.MODE_PRIVATE)
        val staging = File(app.filesDir, "outbox-staging").apply { mkdirs() }
        // A prior handoff may have failed after capture; retry complete files without needing Android's ring buffer.
        staging.listFiles()?.filter { it.name.startsWith("iosmaps-native-") && (it.extension == "pb" || it.extension == "json") }?.forEach { ready ->
            try { Outbox.add(app, ready, ready.name) }
            catch (e: Exception) { DiagLog.post("native staged retry failed ${ready.name}: ${e.javaClass.simpleName}") }
        }
        var queued = 0; var missing = 0; var failed = 0
        for (info in exits) {
            if (info.reason != android.app.ApplicationExitInfo.REASON_CRASH_NATIVE) continue
            val key = "native_outbox_v1_${info.timestamp}_${info.pid}"
            if (prefs.getBoolean(key, false)) continue
            val part = File.createTempFile("native-", ".part", staging)
            try {
                val metadata = org.json.JSONObject().apply {
                    put("package", app.packageName); put("device", Build.MODEL)
                    put("captureVersion", BuildConfig.VERSION_NAME)
                    put("exitTimestamp", info.timestamp); put("pid", info.pid)
                    put("process", info.processName); put("reason", info.reason)
                    put("status", info.status); put("description", info.description)
                }
                val input = info.traceInputStream
                metadata.put("traceAvailable", input != null)
                if (input != null) input.use { stream ->
                    FileOutputStream(part).use { out ->
                        val buffer = ByteArray(64 * 1024)
                        var total = 0L
                        while (true) {
                            val n = stream.read(buffer)
                            if (n < 0) break
                            total += n
                            // Same maximum as trace_receiver.py; fail explicitly without truncating the report.
                            check(total <= 300L * 1024 * 1024) { "native report exceeds receiver limit" }
                            out.write(buffer, 0, n)
                        }
                        out.fd.sync()
                    }
                }
                val meta = File.createTempFile("native-meta-", ".part", staging)
                try {
                    FileOutputStream(meta).use { out ->
                        out.write(metadata.toString().toByteArray(Charsets.UTF_8)); out.fd.sync()
                    }
                    val metaName = "iosmaps-native-${info.timestamp}-${info.pid}-${Outbox.sha256(meta)}.json"
                    val ready = File(staging, metaName)
                    check(meta.renameTo(ready)) { "native metadata publish failed" }
                    Outbox.add(app, ready, metaName)
                } finally { meta.delete() }
                if (input == null || part.length() == 0L) {
                    missing++
                    DiagLog.post("native report unavailable t=${info.timestamp} pid=${info.pid}; retry next start")
                    continue
                }
                val name = "iosmaps-native-${info.timestamp}-${info.pid}-${Outbox.sha256(part)}.pb"
                val ready = File(staging, name)
                check(part.renameTo(ready)) { "native report publish failed" }
                Outbox.add(app, ready, name)
                check(prefs.edit().putBoolean(key, true).commit()) { "native queue marker failed" }
                queued++
            } catch (e: Exception) {
                failed++
                DiagLog.post("native report queue failed t=${info.timestamp}: ${e.javaClass.simpleName} ${e.message}")
            } finally { part.delete() }
        }
        DiagLog.post("native report recovery exits=${exits.size} queued=$queued missing=$missing failed=$failed")
    }

    /** Purpose/Invocation: MainActivity startup installs one handler and recovers retained exits once per process.
     * Contract: guard is resolved before any Flyover decode; native file capture uses application context off-main.
     * Verification: parser/source checks; Android runtime pending authorized build and real report receipt. */
    fun install(ctx: Context) {
        if (!installed.compareAndSet(false, true)) return
        val f = File(ctx.filesDir, "last_crash.txt")
        if (f.exists()) {
            runCatching { DiagLog.post("CRASH-PREV begin"); f.readLines().forEach { DiagLog.post("CRASH-PREV $it") }; DiagLog.post("CRASH-PREV end") }
            f.delete()
        }
        if (Build.VERSION.SDK_INT >= 30) runCatching {
            val am = ctx.getSystemService(ActivityManager::class.java)
            val exits = am.getHistoricalProcessExitReasons(ctx.packageName, 0, 0)
            exits.forEach {
                val line = "EXIT reason=${it.reason} status=${it.status} imp=${it.importance} t=${it.timestamp} desc=${it.description}"
                DiagLog.post(line)
                // Preserve the established ten-minute guard before asynchronous report capture begins.
                if (it.reason == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE) {
                    if (System.currentTimeMillis() - it.timestamp < 10 * 60_000L) surfaceBlocked = true
                }
            }
            if (Build.VERSION.SDK_INT >= 31 && BuildConfig.BOX_BASE.isNotEmpty()) {
                val app = ctx.applicationContext
                thread(name = "native-report-capture") {
                    try { queueNativeReports(app, exits) }
                    catch (e: Exception) { DiagLog.post("native capture unavailable: ${e.javaClass.simpleName} ${e.message}") }
                }
            }
            DiagLog.post("crash trace: surfaceBlocked=$surfaceBlocked")
        }.onFailure { DiagLog.post("exit history unavailable: ${it.javaClass.simpleName} ${it.message}") }
        val prev = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            runCatching {
                val text = "time=${System.currentTimeMillis()} thread=${t.name}\n" + Log.getStackTraceString(e) +
                    "\n--- unsent log lines ---\n" + DiagLog.pending().joinToString("\n")
                f.writeText(text)
                thread { DiagLog.sendNow("CRASH " + text) }.join(2500)
            }
            prev?.uncaughtException(t, e)
        }
        DiagLog.post("crash trace installed")
    }
}
