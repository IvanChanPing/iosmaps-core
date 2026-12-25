package com.iosmaps.core

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.SystemClock
import android.provider.Settings
import android.widget.Toast
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.FileProvider
import com.iosmaps.core.nav.NavTrip
import com.iosmaps.rea.ChromeGlass
import com.iosmaps.rea.CollectionAction
import com.iosmaps.rea.CollectionDialog
import com.iosmaps.rea.MapsAppearance
import com.iosmaps.rea.MapsTypography
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

/** Own FileProvider class (authority <applicationId>.updates), so it can never clash with one declared by a library. */
class UpdateFileProvider : FileProvider()

/**
 * Updater — "Check for updates" (owner 2026-12-23: "add a check like Safari26 for new updates"); port of Safari26's Updater.kt.
 *  - Each time the app comes to the front (MainActivity.onStart, at most once per 30 min) it asks GitHub for the newest
 *    release of IvanChanPing/iosmaps-core (public, no key).
 *  - The build knows its own number (BuildConfig.BUILD_NUMBER = the N of the release tag "build-N-sha", set only by
 *    build.yml). A higher N shows updateDialog: every change since this build (the notes of all releases in between, owner 2026-12-25),
 *    "Update" and "Later". Never shown during navigation.
 *  - Update downloads iosmaps-core.apk (same fixed signing key) to cache/updates, checks its size and SHA-256 against the
 *    release, then opens Android's installer. If "Install unknown apps" is off for this app, that setting opens first and
 *    the install continues when the user comes back. The file is deleted once that build (or a newer one) is running.
 *  - Local and emulator builds (BUILD_NUMBER 0) and the owner's version with logs never check (that one still deletes old downloads). Off switch: Profile > Preferences > App > "Check for updates".
 * Logs "update ..." (NativeCore.log, auto-uploaded). State is main-thread only. Status: phone UNVERIFIED.
 */
object Updater {
    private const val API = "https://api.github.com/repos/IvanChanPing/iosmaps-core/releases/latest"
    private const val LIST = "https://api.github.com/repos/IvanChanPing/iosmaps-core/releases"
    private const val APK = "iosmaps-core.apk"
    private const val PREFS = "updates"
    private const val KEY = "check"
    private const val EVERY_MS = 30 * 60_000L

    internal class Offer(val build: Int, val url: String, val size: Long, val sha256: String?, val notes: String)

    internal var offer by mutableStateOf<Offer?>(null); private set
    /** Download progress 0..100, or null when nothing is downloading. */
    internal var progress by mutableStateOf<Int?>(null); private set
    var enabled by mutableStateOf(true); private set

    private var lastCheck = 0L
    private var checking = false
    private var checkGeneration = 0
    @Volatile private var retryAt = 0L
    private var host = java.lang.ref.WeakReference<Activity>(null)
    @Volatile private var pending: File? = null
    @Volatile private var installing: File? = null
    private val filesLock = Any()
    /** The running download; each one has its own flag, so Cancel followed by Update can never revive the old one. */
    private class Job { @Volatile var cancelled = false }
    @Volatile private var job: Job? = null

    fun setEnabled(ctx: Context, on: Boolean) {
        enabled = on
        ++checkGeneration; checking = false
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply()
        if (!on && progress == null) offer = null
        if (on) { lastCheck = 0L; host.get()?.let(::onOpen) }
    }

    /** Called every time the app comes to the front (MainActivity.onStart). */
    fun onOpen(a: Activity) {
        host = java.lang.ref.WeakReference(a)
        // Back from Android's "Install unknown apps" page with permission granted: continue the waiting install.
        pending?.let { f -> if (a.packageManager.canRequestPackageInstalls()) { pending = null; install(a, f) } }
        if (BuildConfig.BUILD_NUMBER <= 0) return
        cleanup(a.applicationContext, 0) // installed files also expire when checks are disabled or this is a log build
        val now = SystemClock.elapsedRealtime()
        // The version with logs never checks: the public one, which has none, would replace it. It does clear away old downloads.
        val app = a.applicationContext
        enabled = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, true)
        val due = enabled && !BuildConfig.DIAG && now >= retryAt && SmallIssues.expired(lastCheck, now, EVERY_MS, checking)
        if (!due) return
        checking = true
        val generation = ++checkGeneration
        thread(name = "update-check", isDaemon = true) {
            try {
                val found = latest()
                a.runOnUiThread {
                    if (!SmallIssues.current(generation, checkGeneration)) return@runOnUiThread
                    checking = false; lastCheck = SystemClock.elapsedRealtime()
                    if (enabled && progress == null && pending == null && installing == null) offer = found
                    // Retain the newest offered build and any installer/download owner; remove only known APK names.
                    cleanup(app, found?.build ?: 0)
                }
            } catch (e: Exception) { NativeCore.log("update check failed ${e.javaClass.simpleName} ${e.message?.take(120)}") }
            finally { a.runOnUiThread { if (SmallIssues.current(generation, checkGeneration)) checking = false } }
        }
    }

    /** Only normal retention reclaims completed APKs. Attempt failure/cancellation never enters this owner.
     * Installer results release their reference; merely returning to the foreground does not. */
    private fun cleanup(ctx: Context, retained: Int) {
        thread(name = "update-clean", isDaemon = true) { synchronized(filesLock) {
            File(ctx.cacheDir, PREFS).listFiles()?.forEach { f ->
                val n = Regex("^build-(\\d+)(?:-\\d+)?\\.apk$").find(f.name)?.groupValues?.get(1)?.toIntOrNull()
                if (n != null && SmallIssues.reclaim(n, BuildConfig.BUILD_NUMBER, retained,
                        job != null || pending != null || installing != null))
                    NativeCore.log("update removed ${f.name} ok=${f.delete()}")
            }
        } }
    }

    internal fun installerReturned(ctx: Context) {
        synchronized(filesLock) { installing = null }
        cleanup(ctx.applicationContext, 0)
    }

    /** Blocking: the newest release if it is newer than this build. Reply shape read from the live API 2026-12-23. */
    private fun latest(): Offer? {
        val c = open(API)
        try {
            requireOk(c)
            val j = JSONObject(c.inputStream.bufferedReader().use { it.readText() })
            val tag = j.optString("tag_name")
            val n = Regex("^build-(\\d+)-").find(tag)?.groupValues?.get(1)?.toIntOrNull()
            NativeCore.log("update check latest=$tag mine=${BuildConfig.BUILD_NUMBER}")
            if (n == null || n <= BuildConfig.BUILD_NUMBER) return null
            val assets = j.optJSONArray("assets")
            val apk = (0 until (assets?.length() ?: 0)).mapNotNull { assets?.optJSONObject(it) }.firstOrNull { it.optString("name") == APK }
                ?: throw IOException("release $tag has no $APK yet")
            val lines = changesSince(BuildConfig.BUILD_NUMBER, n) // failure must not masquerade as complete history
            return Offer(n, apk.getString("browser_download_url"), apk.optLong("size"),
                apk.optString("digest").takeIf { it.startsWith("sha256:") }?.removePrefix("sha256:"),
                lines.joinToString("\n\n").ifBlank { "A new version of iOS Maps Core is ready." })
        } finally { c.disconnect() }
    }

    /** Release notes are the CHANGELOG lines "- 2026-12-23 15:45 — text": only the text. */
    private fun changes(release: JSONObject) = release.optString("body").lines().filter { it.startsWith("- ") }
        .map { "• " + it.removePrefix("- ").replace(Regex("^\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2} — "), "") }

    /** Blocking: the changes of every release after build [mine] up to [newest], newest first. GitHub lists releases newest first, at most 100 a page. */
    private fun changesSince(mine: Int, newest: Int): List<String> {
        val found = sortedMapOf<Int, List<String>>(reverseOrder())
        var next: String? = "$LIST?per_page=100" // GitHub's documented maximum; follow the server's continuation
        val visited = HashSet<String>()
        while (next != null) {
            check(visited.add(next)) { "release pagination loop" }
            val c = open(next)
            val list = try {
                requireOk(c)
                val result = JSONArray(c.inputStream.bufferedReader().use { it.readText() })
                next = c.getHeaderField("Link")?.split(',')?.firstNotNullOfOrNull { part ->
                    Regex("<([^>]+)>;\\s*rel=\"next\"").find(part)?.groupValues?.get(1)
                }
                result
            } finally { c.disconnect() }
            val builds = (0 until list.length()).mapNotNull { list.optJSONObject(it) }.mapNotNull { r ->
                Regex("^build-(\\d+)-").find(r.optString("tag_name"))?.groupValues?.get(1)?.toIntOrNull()?.let { it to r } }
            for ((n, r) in builds) if (n in mine + 1..newest) found[n] = changes(r)
        }
        check(found.containsKey(newest)) { "latest release missing from change history" }
        NativeCore.log("update changes since=$mine to=$newest releases=${found.size} lines=${found.values.sumOf { it.size }}")
        return found.values.flatten().distinct()
    }

    private fun open(url: String) = (URL(url).openConnection() as HttpURLConnection).apply {
        connectTimeout = 15_000; readTimeout = 30_000
        setRequestProperty("User-Agent", "iOS-Maps-Core"); setRequestProperty("Accept", "*/*")
    }

    /** HTTP failures leave the success cooldown untouched; GitHub rate-limit headers bound retry admission. */
    private fun requireOk(c: HttpURLConnection) {
        if (c.responseCode == 200) return
        if (c.responseCode == 403 || c.responseCode == 429) {
            retryAt = SmallIssues.retryDeadline(SystemClock.elapsedRealtime(), System.currentTimeMillis(),
                c.getHeaderField("Retry-After")?.toDoubleOrNull(), c.getHeaderField("X-RateLimit-Reset")?.toDoubleOrNull(),
                c.getHeaderField("X-RateLimit-Remaining")?.toDoubleOrNull())
        }
        throw IOException("http ${c.responseCode}")
    }

    internal fun dismiss() { synchronized(filesLock) { job?.cancelled = true; job = null }; offer = null; progress = null }

    internal fun download(a: Activity, o: Offer) {
        if (progress != null || pending != null || installing != null) return
        val me = Job(); synchronized(filesLock) { job = me }; progress = 0
        thread(name = "update-download", isDaemon = true) {
            val folder = File(a.cacheDir, PREFS).apply { mkdirs() }
            val completed = File(folder, "build-${o.build}.apk")
            val file = File(folder, "build-${o.build}-${System.nanoTime()}.part")
            try {
                // Completed, validated output belongs to the release, never to a disposable attempt.
                if (completed.isFile && valid(completed, o)) {
                    a.runOnUiThread { if (!me.cancelled && job === me) { progress = null; offer = null; install(a, completed); synchronized(filesLock) { job = null } } }
                    return@thread
                }
                val sha = MessageDigest.getInstance("SHA-256")
                var done = 0L; var shown = 0
                val c = open(o.url)   // GitHub redirects https -> https (followed)
                try {
                    if (c.responseCode != 200) throw IOException("http ${c.responseCode}")
                    c.inputStream.use { input -> file.outputStream().use { out ->
                        val buf = ByteArray(64 * 1024)
                        while (true) {
                            if (me.cancelled) throw IOException("cancelled")
                            val n = input.read(buf); if (n < 0) break
                            out.write(buf, 0, n); sha.update(buf, 0, n); done += n
                            val pct = if (o.size > 0) (done * 100 / o.size).toInt().coerceIn(0, 100) else 0
                            if (pct != shown) { shown = pct; a.runOnUiThread { if (!me.cancelled && job === me) progress = pct } }
                        }
                    } }
                } finally { c.disconnect() }
                if (o.size > 0 && done != o.size) throw IOException("size $done of ${o.size}")
                val hex = sha.digest().joinToString("") { "%02x".format(it) }
                if (o.sha256 != null && !hex.equals(o.sha256, ignoreCase = true)) throw IOException("checksum differs")
                synchronized(filesLock) {
                    if (me.cancelled || job !== me) throw IOException("cancelled")
                    if (!file.renameTo(completed)) throw IOException("couldn't publish downloaded APK")
                }
                NativeCore.log("update downloaded build=${o.build} bytes=$done")
                a.runOnUiThread { if (!me.cancelled && job === me) { progress = null; offer = null; install(a, completed); synchronized(filesLock) { job = null } } }
            } catch (e: Exception) {
                file.delete()
                NativeCore.log("update download failed ${e.javaClass.simpleName} ${e.message?.take(120)}")
                a.runOnUiThread {
                    if (me.cancelled || job !== me) return@runOnUiThread
                    synchronized(filesLock) { job = null }
                    progress = null   // the dialog stays open, so Update can be tapped again
                    Toast.makeText(a, "The update couldn't be downloaded", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    /** Reuse only the exact release artifact after size/hash validation, including after process restart. */
    private fun valid(file: File, o: Offer): Boolean {
        if (o.size > 0 && file.length() != o.size) return false
        val expected = o.sha256 ?: return false // no digest -> download fresh rather than trust a cached file
        val sha = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input -> val bytes = ByteArray(64 * 1024); while (true) {
            val count = input.read(bytes); if (count < 0) break; sha.update(bytes, 0, count)
        } }
        return sha.digest().joinToString("") { "%02x".format(it) }.equals(expected, ignoreCase = true)
    }

    private fun install(a: Activity, f: File) {
        try {
            if (!a.packageManager.canRequestPackageInstalls()) {
                pending = f   // Android asks once per app; onOpen continues when the user comes back
                NativeCore.log("update asking for install permission")
                Toast.makeText(a, "Allow iOS Maps Core to install the update", Toast.LENGTH_LONG).show()
                a.startActivity(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${a.packageName}")))
                return
            }
            NativeCore.log("update opening installer")
            installing = f
            val intent = Intent(Intent.ACTION_VIEW)
                .setDataAndType(FileProvider.getUriForFile(a, a.packageName + ".updates", f), "application/vnd.android.package-archive")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            (a as MainActivity).launchUpdateInstaller(intent)
        } catch (e: Exception) {
            NativeCore.log("update install failed ${e.javaClass.simpleName} ${e.message?.take(120)}")
            Toast.makeText(a, "The update couldn't be opened", Toast.LENGTH_LONG).show()
        }
    }
}

/** updateDialog — rounded white (dark at night) box in the middle: bold "Build N is available", grey "Changes since your build M", the list of
 *  changes (scrolls by itself, so the buttons stay in view), then blue "Update (100 MB)" and "Later"; while downloading "Downloading… 43%" and blue "Cancel". Hosted by MainActivity. */
@Composable
internal fun UpdateDialog(a: Activity) {
    val trip by NavTrip.state.collectAsState()
    val navigating = trip?.let { it.trip != 0L && it.active && !it.ended } ?: false
    val offer = Updater.offer ?: return
    if (navigating) return
    val progress = Updater.progress
    val text = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = MapsAppearance.foreground)
    // Back or a tap outside closes the offer, but never stops a running download by accident (Cancel does that).
    CollectionDialog("Build ${offer.build} is available", { if (Updater.progress == null) Updater.dismiss() }) {
        if (progress == null) {
            BasicText("Changes since your build ${BuildConfig.BUILD_NUMBER}", style = text.copy(fontSize = 13.sp, color = ChromeGlass.gray))
            Box(Modifier.heightIn(max = 300.dp).verticalScroll(rememberScrollState())) { BasicText(offer.notes, style = text) }
            CollectionAction("Update (${offer.size / 1_000_000} MB)") { Updater.download(a, offer) }
            CollectionAction("Later") { Updater.dismiss() }
        } else {
            BasicText("Downloading… $progress%", style = text)
            CollectionAction("Cancel") { Updater.dismiss() }
        }
    }
}
