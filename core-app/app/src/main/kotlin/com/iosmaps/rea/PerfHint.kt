package com.iosmaps.rea

import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.PerformanceHintManager
import android.view.FrameMetrics
import android.view.Window
import java.io.File

/**
 * PerfHint — ADPF CPU performance hint for the UI thread + RenderThread (user 2026-12-05: "make it fast but don't drain the
 * battery unnecessarily", "a fallback for each, considering each phone is different").
 *
 * WHY: trace user-20261205-0756 — during the 17 slow frames the main thread ran on cpu2 at ~2.46 GHz average (max 3.15 GHz),
 * never on the 3.30 GHz prime core. HWUI's own hint session covers UI+RenderThread only when the vendor sets
 * debug.hwui.use_hint_manager (AOSP libs/hwui/Properties.cpp: useHintManager default false), so we cannot rely on it.
 * HOW: one PerformanceHintManager session for {main tid, RenderThread tid}; every drawn frame reports FrameMetrics
 * TOTAL_DURATION against that frame's DEADLINE. The system raises clocks / moves to a bigger core only when frames run
 * long and drops them quickly when they are short (source.android.com Performance Hint API: "ramp up more aggressively ...
 * and lower the clocks quickly when the workload is complete"). No frames drawn = no reports = no boost. Closed in onPause.
 * FALLBACKS (each logged once, app keeps working with the normal scheduler):
 *  1. API < 31 -> off.  2. no PerformanceHintManager / preferredUpdateRateNanos < 0 (device has no ADPF) -> off.
 *  3. RenderThread tid not found -> main thread only.  4. createHintSession null or throws with both tids -> retry main only
 *  -> else off.  5. any report/update exception -> session closed, off until next resume.  6. LiveTune.adpfHint=false -> off.
 * Logs: "adpf ..." via DiagLog (auto-upload). Phone effect unverified.
 */
internal object PerfHint {
    private var session: PerformanceHintManager.Session? = null
    private var listener: Window.OnFrameMetricsAvailableListener? = null
    private var window: Window? = null
    private var thread: HandlerThread? = null
    private var target = 0L
    private var said = false

    /** debug.hwui.use_hint_manager, read once off the main thread; null = not read yet. */
    @Volatile private var hwuiHints: Boolean? = null
    @Volatile private var wanted = false

    fun start(w: Window) {
        if (!LiveTune.adpfHint || session != null) return
        wanted = true
        // Research 2026-12-05: when the vendor sets debug.hwui.use_hint_manager=true, HWUI already runs this exact
        // session itself (AOSP CanvasContext.cpp: updateTargetWorkDuration(frameDeadline - intendedVsync) +
        // reportActualWorkDuration per frame, UI+RenderThread+CommonPool tids, plus load reset/increase hints).
        // Pixel power HAL sets it true (hardware/google/pixel power-libperfmgr/aidl/device.mk); Samsung Fold6/7
        // prop dumps show true; AOSP default false. A second session would only duplicate per-frame reports -> skip.
        val known = hwuiHints
        if (known == null) {
            Thread({
                hwuiHints = runCatching {
                    ProcessBuilder("getprop", "debug.hwui.use_hint_manager").start().inputStream.bufferedReader().readText().trim() == "true"
                }.getOrDefault(false) // unreadable -> treat as off -> our own session is the fallback
                w.decorView.post { if (wanted) start(w) }
            }, "PerfHintProbe").start()
            return
        }
        if (known) { once("adpf off: system HWUI already sends frame hints (debug.hwui.use_hint_manager=true)"); return }
        if (Build.VERSION.SDK_INT < 31) { once("adpf off: api ${Build.VERSION.SDK_INT} < 31"); return }
        try {
            val pm = w.context.getSystemService(PerformanceHintManager::class.java)
            if (pm == null || pm.preferredUpdateRateNanos < 0) { once("adpf off: device has no performance hint support"); return }
            val hz = w.decorView.display?.refreshRate?.takeIf { it > 1f } ?: 60f
            val chip = ChipProfile.current()
            target = (1_000_000_000L / hz * chip.targetScale).toLong()
            val main = android.os.Process.myTid()
            val rt = if (chip.includeRenderThread) renderThreadTid() else -1
            var tids = if (rt > 0) intArrayOf(main, rt) else intArrayOf(main)
            var s = runCatching { pm.createHintSession(tids, target) }.getOrNull()
            if (s == null && tids.size > 1) { tids = intArrayOf(main); s = runCatching { pm.createHintSession(tids, target) }.getOrNull() }
            if (s == null) { once("adpf off: createHintSession refused"); return }
            session = s
            val t = HandlerThread("PerfHint").also { it.start() }
            thread = t
            val l = Window.OnFrameMetricsAvailableListener { _, m, _ ->
                val ss = session ?: return@OnFrameMetricsAvailableListener
                try {
                    val dl = m.getMetric(FrameMetrics.DEADLINE)
                    val want = if (dl > 0) (dl * chip.targetScale).toLong() else 0L
                    if (want > 0 && kotlin.math.abs(want - target) > 500_000) { target = want; ss.updateTargetWorkDuration(want) }
                    val total = m.getMetric(FrameMetrics.TOTAL_DURATION)
                    if (total > 0) ss.reportActualWorkDuration(total)
                } catch (e: Exception) { DiagLog.post("adpf report failed ${e.javaClass.simpleName} -> off"); stop() }
            }
            w.addOnFrameMetricsAvailableListener(l, Handler(t.looper))
            listener = l; window = w
            DiagLog.post("adpf on tids=${tids.joinToString()} renderThread=${rt > 0} target=${target / 1000}us chip=${chip.soc} profile=${chip.name} rate=${pm.preferredUpdateRateNanos / 1000}us")
        } catch (e: Exception) { DiagLog.post("adpf off: ${e.javaClass.simpleName} ${e.message}"); stop() }
    }

    fun stop() {
        wanted = false
        val w = window; val l = listener
        if (w != null && l != null) runCatching { w.removeOnFrameMetricsAvailableListener(l) }
        runCatching { session?.close() }
        thread?.quitSafely()
        session = null; listener = null; window = null; thread = null
    }

    private fun once(msg: String) { if (!said) { said = true; DiagLog.post(msg) } }

    /** Our process's RenderThread linux tid, from /proc/self/task/<tid>/comm; -1 if absent. */
    private fun renderThreadTid(): Int = runCatching {
        File("/proc/self/task").listFiles()?.firstOrNull { runCatching { File(it, "comm").readText().trim() == "RenderThread" }.getOrDefault(false) }
            ?.name?.toInt() ?: -1
    }.getOrDefault(-1)
}

/**
 * ChipProfile — per-chip settings for PerfHint (user 2026-12-05: "Pixel has a different chip, so does OPPO, Samsung etc.
 * We can optimise for each with fallback").
 * Chip identity = Build.SOC_MANUFACTURER / SOC_MODEL (API 31+, same floor as ADPF). Lookup order: exact model -> maker ->
 * DEFAULT. Research 2026-12-05: on Snapdragon (QTI) ADPF createHintSession maps to Qualcomm QAPE hint_low_latency +
 * set_desired_content_rate (docs.qualcomm.com 80-PK177-134 "Google ADPF and QAPE"), so ADPF is already the vendor path
 * there; OPPO/OnePlus publish no app performance SDK; Samsung's Galaxy Performance SDK is a 2020 v1.0 jar (not used).
 * All entries start EQUAL to DEFAULT on purpose: no measured per-chip data yet. Tune an entry only from a phone's
 * uploaded "adpf on ... chip=" + DBG/jank lines, never by guess.
 * targetScale: <1 asks for headroom (boost earlier, more power), 1 = exact frame deadline.
 */
internal data class ChipProfile(val name: String, val targetScale: Double = 1.0, val includeRenderThread: Boolean = true) {
    var soc = "?"; private set
    companion object {
        private val DEFAULT = ChipProfile("default")
        private val BY_MAKER = mapOf(
            "qti" to ChipProfile("snapdragon"),   // OnePlus, most OPPO, Samsung Galaxy S (US/most), Xiaomi
            "google" to ChipProfile("tensor"),    // Pixel 6+
            "mediatek" to ChipProfile("dimensity"), // OPPO Find X8/X9, Xiaomi, Vivo
            "samsung" to ChipProfile("exynos"),   // Galaxy S (some regions), A series
        )
        private val BY_MODEL = emptyMap<String, ChipProfile>() // e.g. "SM8650" (Snapdragon 8 Gen 3) once measured
        fun current(): ChipProfile {
            if (Build.VERSION.SDK_INT < 31) return DEFAULT.copy().also { it.soc = "api${Build.VERSION.SDK_INT}" }
            val maker = Build.SOC_MANUFACTURER.orEmpty(); val model = Build.SOC_MODEL.orEmpty()
            val p = BY_MODEL[model.uppercase()] ?: BY_MAKER[maker.lowercase()] ?: DEFAULT
            return p.copy().also { it.soc = "$maker/$model" }
        }
    }
}
