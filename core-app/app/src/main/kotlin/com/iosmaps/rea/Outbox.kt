package com.iosmaps.rea

import com.iosmaps.core.BuildConfig

import android.content.Context
import androidx.work.BackoffPolicy
import androidx.work.Constraints
import androidx.work.ExistingWorkPolicy
import androidx.work.NetworkType
import androidx.work.OneTimeWorkRequestBuilder
import androidx.work.WorkManager
import androidx.work.Worker
import androidx.work.WorkerParameters
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.concurrent.TimeUnit

/**
 * Outbox — durable delivery of traces and log batches to the box (Codex review 01a23199 plan, 2026-12-01).
 * Flow: a finished file is moved into filesDir/outbox (survives process death / reboot) -> kick() enqueues ONE unique
 * WorkManager job "outbox" (needs network, exponential backoff from 10 s) -> OutboxWorker POSTs each file raw to
 * trace-receiver (Caddy /trace-upload -> 127.0.0.1:8799 -> HC volume uploads/iosmaps-traces) with X-Upload-Id = file name
 * and X-Sha256; the file is deleted ONLY when the JSON receipt echoes the same sha256 and byte count. Anything else ->
 * Result.retry(). Log batches are capped at 200 files (oldest dropped) so an offline phone cannot fill storage.
 * Observability: DiagLog "outbox add/sent/retry ..." lines.
 */
internal object Outbox {
    val URL_BASE = BuildConfig.BOX_BASE + "/trace-upload/upload/"
    private const val MAX_LOG_FILES = 200

    fun dir(c: Context): File = File(c.applicationContext.filesDir, "outbox").apply { mkdirs() }

    /** Purpose: publish a complete file before the upload worker can see it.
     * Invocation: AppTrace, MethodTrace and CrashTrace call add after closing their capture.
     * Contract: fallback copies go to app-private staging, fsync, then atomic rename; errors retain src.
     * Verification: Kotlin syntax/source review; device delivery pending an authorized build. */
    fun add(c: Context, src: File, name: String) {
        if (BuildConfig.BOX_BASE.isEmpty()) { src.delete(); return }   // no collector in this build: nothing is kept
        val dst = File(dir(c), name)
        require(name.matches(Regex("[A-Za-z0-9._-]{1,128}"))) { "invalid outbox name" }
        if (!src.renameTo(dst)) {
            val staging = File(c.applicationContext.filesDir, "outbox-staging").apply { mkdirs() }
            val part = File.createTempFile("copy-", ".part", staging)
            try {
                java.io.FileOutputStream(part).use { out ->
                    src.inputStream().use { it.copyTo(out) }
                    out.fd.sync()
                }
                check(part.renameTo(dst)) { "outbox publish failed" }
                src.delete()
            } finally { part.delete() }
        }
        if (name.startsWith("iosmaps-log-")) {
            val logs = dir(c).listFiles { f -> f.name.startsWith("iosmaps-log-") }?.sortedBy { it.name } ?: emptyList()
            logs.take((logs.size - MAX_LOG_FILES).coerceAtLeast(0)).forEach { it.delete() }
        } else DiagLog.post("outbox add $name bytes=${dst.length()}")
        kick(c)
    }

    fun kick(c: Context) {
        val req = OneTimeWorkRequestBuilder<OutboxWorker>()
            .setConstraints(Constraints.Builder().setRequiredNetworkType(NetworkType.CONNECTED).build())
            .setBackoffCriteria(BackoffPolicy.EXPONENTIAL, 10, TimeUnit.SECONDS)
            .build()
        WorkManager.getInstance(c.applicationContext).enqueueUniqueWork("outbox", ExistingWorkPolicy.APPEND_OR_REPLACE, req)
    }

    fun sha256(f: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        f.inputStream().use { i -> val b = ByteArray(1 shl 16); while (true) { val n = i.read(b); if (n < 0) break; md.update(b, 0, n) } }
        return md.digest().joinToString("") { "%02x".format(it) }
    }

    /** One raw POST; true only when the receipt matches this file's sha256 and length. */
    fun send(f: File): Pair<Boolean, String> {
        val sha = sha256(f); val len = f.length()
        val conn = URL(URL_BASE + f.name).openConnection() as HttpURLConnection
        return try {
            conn.requestMethod = "POST"; conn.doOutput = true; conn.connectTimeout = 15000; conn.readTimeout = 120000
            conn.setRequestProperty("X-Upload-Id", f.name); conn.setRequestProperty("X-Sha256", sha)
            conn.setRequestProperty("Content-Type", "application/octet-stream")
            conn.setFixedLengthStreamingMode(len)
            conn.outputStream.use { o -> f.inputStream().use { it.copyTo(o) } }
            val code = conn.responseCode
            val body = (if (code in 200..299) conn.inputStream else conn.errorStream)?.bufferedReader()?.use { it.readText() } ?: ""
            if (code != 200) return false to "http=$code $body".take(160)
            val r = JSONObject(body)
            val ok = r.optString("sha256") == sha && r.optLong("bytes") == len
            ok to "http=200 dup=${r.optBoolean("duplicate")} name=${r.optString("name")} receiptOk=$ok"
        } finally { conn.disconnect() }
    }
}

class OutboxWorker(ctx: Context, params: WorkerParameters) : Worker(ctx, params) {
    override fun doWork(): Result {
        val files = Outbox.dir(applicationContext).listFiles()?.filter { it.isFile }?.sortedBy { it.name } ?: return Result.success()
        if (BuildConfig.BOX_BASE.isEmpty()) { files.forEach { it.delete() }; return Result.success() }   // left by an earlier version with logs
        var retry = false
        for (f in files) {
            val (ok, info) = try { Outbox.send(f) } catch (t: Throwable) { false to "${t.javaClass.simpleName} ${t.message}" }
            if (ok) { f.delete(); if (!f.name.startsWith("iosmaps-log-")) DiagLog.post("outbox sent ${f.name} $info") }
            else { retry = true; DiagLog.post("outbox retry ${f.name} attempt=$runAttemptCount $info") }
        }
        return if (retry) Result.retry() else Result.success()
    }
}
