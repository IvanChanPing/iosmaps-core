package com.iosmaps.core.nav

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.MediaPlayer
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import android.speech.tts.Voice
import com.iosmaps.core.BuildConfig
import com.iosmaps.rea.DiagLog
import com.iosmaps.rea.flyover.FlyoverRules
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.security.MessageDigest
import java.util.ArrayDeque
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/**
 * NavVoice — the spoken turn-by-turn voice of a live trip (setting "Spoken Voice"). Kotlin port of the test app's
 * NavVoice.java (iosmaps-nav-screens eb28f81), same behaviour:
 *  - Gemini voices (Achernar / Kore / Aoede / Leda) come from the box relay (navtts-relay, POST <box>/navtts/v1/speak,
 *    {"text","voice"} + X-Nav-Token); the Gemini key stays on the box. The relay host comes from the CI secret
 *    (BuildConfig.BOX_BASE) and the token from CI secret NAV_TTS_TOKEN (BuildConfig.NAV_TTS_TOKEN); either empty = the
 *    phone's Google voice only.
 *  - every route line is fetched in order when a route arrives ([prefetch]; free tier = 3 lines a minute), cached as WAV in
 *    cacheDir/navtts by sha256(voice|text); a line due before its audio is ready jumps the queue and waits up to
 *    NAV_VOICE_WAIT_MS (live hook, default 4 s), then the Google voice speaks it.
 *  - "Google" = best installed US English voice (offline preferred); "Google (best online)" = best streaming one.
 *  - prompts never cut each other off: up to 4 wait (oldest dropped); audio focus taken per prompt (may duck), a call
 *    taking focus stops it and the caller hears started(false) so C++ may say it again while its window lasts.
 * Left out on purpose: the test app's on-phone Gemini (ML Kit GenAI) availability probe — it only logged, and would add a
 * dependency. Logging: DiagLog "iosnav voice ...". Status: compile-only on CI; playback on a phone UNVERIFIED.
 * Threading: every public call on the main thread; downloads on two single-thread executors.
 */
class NavVoice(ctx: Context, private val attrs: AudioAttributes) {
    companion object {
        /** Voices offered in "Spoken Voice" (user shortlist 2026-12-05). */
        val CHOICES = arrayOf("Achernar", "Kore", "Aoede", "Leda", "Google", "Google (best online)")
        const val GOOGLE = "Google"
        const val GOOGLE_ONLINE = "Google (best online)"
        val NAV_SPEECH: AudioAttributes = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_ASSISTANCE_NAVIGATION_GUIDANCE)
            .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build()
        private val relayUrl = if (BuildConfig.BOX_BASE.isEmpty()) "" else BuildConfig.BOX_BASE + "/navtts/v1/speak"
        fun hasRelay() = relayUrl.isNotEmpty() && BuildConfig.NAV_TTS_TOKEN.isNotEmpty()
        private fun isGemini(voice: String) = voice != GOOGLE && voice != GOOGLE_ONLINE
    }

    private class Item(val voice: String, val text: String, val volume: Float, val done: (() -> Unit)?, val started: ((Boolean) -> Unit)?)

    private val ctx = ctx.applicationContext
    private val dir = File(this.ctx.cacheDir, "navtts").apply { mkdirs() }
    private val pool: ExecutorService = Executors.newSingleThreadExecutor()     // prefetch, in route order
    private val urgent: ExecutorService = Executors.newSingleThreadExecutor()   // a line due now that is not downloaded yet
    private val http = OkHttpClient.Builder().callTimeout(240, TimeUnit.SECONDS).readTimeout(240, TimeUnit.SECONDS).build()
    private val inFlight: MutableSet<String> = ConcurrentHashMap.newKeySet()
    private val main = Handler(Looper.getMainLooper())
    private val pending = ArrayDeque<Item>()
    private var tts: TextToSpeech? = null
    private var ttsReady = false
    @Volatile private var ttsFailed = false
    @Volatile private var bestOffline: Voice? = null
    @Volatile private var bestOnline: Voice? = null
    private var player: MediaPlayer? = null
    private var waiting = false
    private var ttsSpeaking = false
    private var onDone: (() -> Unit)? = null
    private var onStarted: ((Boolean) -> Unit)? = null
    private var focus: AudioFocusRequest? = null
    private var utteranceId = ""
    private var utteranceSeq = 0

    init {
        tts = TextToSpeech(this.ctx) { status ->
            val t = tts
            if (t == null) { DiagLog.post("iosnav voice init after release ignored status=$status"); return@TextToSpeech }
            ttsReady = status == TextToSpeech.SUCCESS
            if (ttsReady) {
                t.setLanguage(Locale.US)
                t.setAudioAttributes(attrs)
                val all = t.voices
                bestOffline = bestGoogleVoice(all); bestOnline = bestOnlineVoice(all)
                bestOffline?.let { t.setVoice(it) }
                t.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
                    override fun onStart(id: String) {}
                    override fun onDone(id: String) { main.post { if (id == utteranceId) finished() } }
                    @Deprecated("Deprecated in Java") override fun onError(id: String) {
                        main.post { if (id == utteranceId) finished() }; DiagLog.post("iosnav voice google error id=$id")
                    }
                    override fun onStop(id: String, interrupted: Boolean) { main.post { if (id == utteranceId) finished() } }
                })
                DiagLog.post("iosnav voice google ready voice=${bestOffline?.name ?: "default"} online=${bestOnline?.name ?: "none"}")
                main.post { playNext() }   // prompts that came before the engine was ready
            } else { ttsFailed = true; DiagLog.post("iosnav voice google init failed status=$status"); main.post { playNext() } }
        }
        DiagLog.post("iosnav voice relay=" + if (hasRelay()) "present" else "absent (Google voice only)")
    }

    /** Best installed US English voice, highest quality, offline preferred among equals; null = engine default. */
    private fun bestGoogleVoice(voices: Set<Voice>?): Voice? {
        var best: Voice? = null
        for (v in voices ?: return null) {
            if (v.locale.language != "en" || v.locale.country != "US") continue
            if (v.features?.contains(TextToSpeech.Engine.KEY_FEATURE_NOT_INSTALLED) == true) continue
            val b = best
            if (b == null || v.quality > b.quality || (v.quality == b.quality && b.isNetworkConnectionRequired && !v.isNetworkConnectionRequired)) best = v
        }
        return best
    }

    /** Best streaming US English voice, highest quality, lowest latency among equals; null when none. */
    private fun bestOnlineVoice(voices: Set<Voice>?): Voice? {
        var best: Voice? = null
        for (v in voices ?: return null) {
            if (v.locale.language != "en" || v.locale.country != "US" || !v.isNetworkConnectionRequired) continue
            val b = best
            if (b == null || v.quality > b.quality || (v.quality == b.quality && v.latency < b.latency)) best = v
        }
        return best
    }

    /** Fetches every line in the background so it is ready before it is needed (no-op for Google voices or no relay). */
    fun prefetch(voice: String, lines: Collection<String>) {
        if (!isGemini(voice) || !hasRelay()) return
        for (line in lines) fetch(voice, line, pool)
        DiagLog.post("iosnav voice prefetch voice=$voice lines=${lines.size}")
    }

    /** Speaks one line (volume 0..1); [done] when playback ends, [started] whether it really started. */
    fun speak(voice: String, text: String, volume: Float, done: (() -> Unit)?, started: ((Boolean) -> Unit)? = null) =
        speak(Item(voice, text, volume, done, started), false)

    private fun speak(n: Item, waited: Boolean) {
        val voice = n.voice; val text = n.text
        if (busy() || (!ttsReady && !ttsFailed && tts != null && !(isGemini(voice) && hasRelay() && file(voice, text).exists()))) {
            if (pending.size >= 4) {
                val dropped = pending.pollFirst()
                DiagLog.post("iosnav voice queue full, dropped \"${dropped?.text}\"")
                dropped?.started?.invoke(false)
            }
            pending.addLast(n)
            DiagLog.post("iosnav voice queued (${if (busy()) "speaking" else "engine starting"}) n=${pending.size} \"$text\"")
            return
        }
        if (!waited && isGemini(voice) && hasRelay() && !file(voice, text).exists()) {
            val waitMs = FlyoverRules.dbl("NAV_VOICE_WAIT_MS", 4000.0).toLong()
            if (waitMs > 0) {
                fetch(voice, text, urgent)
                waiting = true
                val t0 = SystemClock.uptimeMillis()
                DiagLog.post("iosnav voice waiting for gemini max=${waitMs}ms \"$text\"")
                main.postDelayed(object : Runnable {
                    override fun run() {
                        if (!waiting) return   // stopped meanwhile
                        val ms = SystemClock.uptimeMillis() - t0
                        val ready = file(voice, text).exists()
                        if (!ready && ms < waitMs) { main.postDelayed(this, 150); return }
                        waiting = false
                        DiagLog.post("iosnav voice wait ${if (ready) "ready" else "timed out -> google"} ms=$ms \"$text\"")
                        speak(n, true)
                    }
                }, 150)
                return
            }
        }
        if (!takeFocus()) {
            DiagLog.post("iosnav voice skipped: audio focus refused (call in progress?) \"$text\"")
            n.started?.invoke(false); n.done?.invoke(); playNext(); return
        }
        onDone = n.done; onStarted = n.started
        val f = file(voice, text)
        if (isGemini(voice) && hasRelay() && f.exists()) {
            val mp = MediaPlayer()
            try {
                mp.setAudioAttributes(attrs)
                mp.setDataSource(f.absolutePath)
                mp.setVolume(n.volume, n.volume)
                mp.setOnCompletionListener { p -> if (p === player) finished() }
                mp.setOnErrorListener { p, w, e -> DiagLog.post("iosnav voice gemini play error $w/$e"); if (p === player) finished(); true }
                mp.setOnPreparedListener { p -> if (p === player) { p.start(); reportStarted(true) } }
                player = mp
                mp.prepareAsync()   // off the main thread (review B28)
                DiagLog.post("iosnav voice engine=gemini voice=$voice \"$text\"")
                return
            } catch (e: Exception) {
                if (player === mp) player = null
                mp.release()
                DiagLog.post("iosnav voice gemini play failed ${e.javaClass.simpleName} -> google")
            }
        } else if (isGemini(voice)) {
            DiagLog.post("iosnav voice gemini not ready (${if (hasRelay()) "not fetched yet" else "no relay"}) -> google")
            if (hasRelay()) fetch(voice, text, pool)   // ready for the next time this line is spoken
        }
        val t = tts
        if (!ttsReady || t == null) { DiagLog.post("iosnav voice google not ready, line skipped"); reportStarted(false); finished(); return }
        val p = Bundle().apply { putFloat(TextToSpeech.Engine.KEY_PARAM_VOLUME, n.volume) }
        val want = if (voice == GOOGLE_ONLINE && bestOnline != null) bestOnline else bestOffline
        if (want != null && want != t.voice) t.setVoice(want)
        ttsSpeaking = true
        utteranceId = "iosnav-" + (++utteranceSeq)
        if (t.speak(text, TextToSpeech.QUEUE_FLUSH, p, utteranceId) == TextToSpeech.ERROR) {   // review B07: never wait forever
            DiagLog.post("iosnav voice google refused the line")
            reportStarted(false); finished(); return
        }
        reportStarted(true)
        DiagLog.post("iosnav voice engine=google voice=${want?.name ?: "default"} \"$text\"")
    }

    fun stop() { pending.clear(); stopCurrent() }

    /** Drops prompts still waiting (a new route / step makes them stale); the one playing finishes. */
    fun clearPending() {
        for (n in pending) n.started?.invoke(false)
        if (pending.isNotEmpty()) DiagLog.post("iosnav voice dropped ${pending.size} stale queued prompt(s)")
        pending.clear()
    }

    fun release() {
        stop()
        pool.shutdownNow(); urgent.shutdownNow()
        tts?.shutdown(); tts = null
    }

    private fun stopCurrent() {
        ttsSpeaking = false; waiting = false; utteranceId = ""; onDone = null; onStarted = null
        player?.let { mp -> player = null; try { mp.stop() } catch (_: IllegalStateException) {}; mp.release() }
        tts?.stop()
        releaseFocus()
    }

    private fun reportStarted(ok: Boolean) { val s = onStarted; onStarted = null; s?.invoke(ok) }

    private fun takeFocus(): Boolean {
        val am = ctx.getSystemService(AudioManager::class.java) ?: return true
        releaseFocus()
        val req = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK)
            .setAudioAttributes(attrs)
            .setOnAudioFocusChangeListener({ change ->
                if (change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                    DiagLog.post("iosnav voice audio focus lost ($change) -> prompt stopped")
                    stopCurrent(); playNext()
                }
            }, main).build()
        if (am.requestAudioFocus(req) == AudioManager.AUDIOFOCUS_REQUEST_FAILED) return false
        focus = req
        return true
    }

    private fun releaseFocus() {
        val f = focus ?: return
        ctx.getSystemService(AudioManager::class.java)?.abandonAudioFocusRequest(f)
        focus = null
    }

    private fun busy() = player != null || ttsSpeaking || waiting

    private fun playNext() {
        if (busy() || pending.isEmpty()) return
        speak(pending.pollFirst()!!, false)
    }

    private fun finished() {
        player?.release(); player = null
        ttsSpeaking = false; utteranceId = ""
        reportStarted(false)   // ended before it was reported as started (prepare error)
        releaseFocus()
        val d = onDone; onDone = null
        d?.invoke()
        playNext()
    }

    private fun file(voice: String, text: String): File {
        val h = MessageDigest.getInstance("SHA-256").digest("$voice|$text".toByteArray(Charsets.UTF_8))
        return File(dir, h.joinToString("") { "%02x".format(it) } + ".wav")
    }

    /** Downloads one line on [queue]; each task re-checks the cache and writes its own temp file, so duplicates are harmless. */
    private fun fetch(voice: String, text: String, queue: ExecutorService) {
        val f = file(voice, text)
        if (f.exists()) return
        val key = (if (queue === urgent) "u:" else "p:") + f.name
        if (!inFlight.add(key)) return
        queue.execute {
            try {
                if (f.exists()) return@execute
                val t0 = System.currentTimeMillis()
                val body = JSONObject().put("text", text).put("voice", voice).toString().toRequestBody("application/json".toMediaType())
                val req = Request.Builder().url(relayUrl).header("X-Nav-Token", BuildConfig.NAV_TTS_TOKEN).post(body).build()
                val tmp = File(dir, f.name + "." + Thread.currentThread().id + ".tmp")
                http.newCall(req).execute().use { r ->
                    if (r.code != 200) { DiagLog.post("iosnav voice fetch http=${r.code} voice=$voice"); return@execute }
                    r.body.byteStream().use { input -> FileOutputStream(tmp).use { input.copyTo(it, 16384) } }
                }
                if (!tmp.renameTo(f)) DiagLog.post("iosnav voice cache rename failed")
                DiagLog.post("iosnav voice fetched ms=${System.currentTimeMillis() - t0} bytes=${f.length()} \"$text\"")
            } catch (e: Exception) {
                DiagLog.post("iosnav voice fetch failed ${e.javaClass.simpleName}: ${e.message}")
            } finally {
                inFlight.remove(key)
            }
        }
    }
}
