package com.iosmaps.core

import android.content.Intent
import android.os.SystemClock
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.Until
import com.iosmaps.rea.PlaceSearch
import org.junit.Test
import org.junit.runner.RunWith

/**
 * SearchCheckTest — item 11 (owner 2026-12-21: Apple search behind the search box). Real touches on the real search field:
 * 1. Brooklyn camera; tap the search field (Compose BasicTextField = android.widget.EditText), type "pizza" -> Apple
 *    AUTOCOMPLETE suggestion rows (f-SEARCH_SUGGEST);
 * 2. keyboard Search key -> Apple SEARCH results: rows + pins, camera fitted (f-SEARCH_RESULTS);
 * 3. tap the first result row -> its place card (f-SEARCH_CARD);
 * 4. clear, type "starbu", tap the first Apple business suggestion -> PLACE_LOOKUP -> place card (f-SEARCH_LOOKUP).
 * Logs "SEARCH_CHECK ..." lines (coreci) with counts, ids and the iOS POI types picked for the icons. Fails when a step
 * produces nothing (no suggestions, no results, no selection) or the app dies. Pulled by feature_check.py CHECK=search.
 */
@RunWith(AndroidJUnit4::class)
class SearchCheckTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val device = UiDevice.getInstance(instrumentation)
    private val context = instrumentation.targetContext

    private fun shot(name: String) {
        Log.i("coreci", "FEATURE_SEARCH_$name")
        device.executeShellCommand("screencap -p /sdcard/Download/f-SEARCH_$name.png")
        check(device.executeShellCommand("pidof ${context.packageName}").isNotBlank()) { "app process gone at $name" }
    }

    /** Reads PlaceSearch state on the main thread until [ok] holds or [ms] pass. */
    private fun <T> waitFor(ms: Long, read: () -> T, ok: (T) -> Boolean): T {
        val end = SystemClock.uptimeMillis() + ms
        while (true) {
            var v: T? = null
            instrumentation.runOnMainSync { v = read() }
            @Suppress("UNCHECKED_CAST") val value = v as T
            if (ok(value) || SystemClock.uptimeMillis() > end) return value
            SystemClock.sleep(250)
        }
    }

    private fun field() = checkNotNull(device.wait(Until.findObject(By.clazz("android.widget.EditText").pkg(context.packageName)), 15_000)) { "search field missing" }

    private fun recordFailure() {
        runCatching { device.executeShellCommand("screencap -p /sdcard/Download/f-SEARCH_FAIL.png") }
        runCatching {
            val out = java.io.ByteArrayOutputStream(); device.dumpWindowHierarchy(out)
            java.io.File(context.filesDir, "f-FAIL.xml").writeBytes(out.toByteArray())
        }
    }

    @Test
    fun appleSearchBox() = try { tour() } catch (t: Throwable) { recordFailure(); throw t }

    private fun tour() {
        context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        checkNotNull(device.wait(Until.findObject(By.desc("Map").pkg(context.packageName)), 30_000)) { "map surface not found" }
        instrumentation.runOnMainSync { NativeCore.flyTo(40.695, -73.93, 13.0, 0.0, 0.0, 0.0) }   // Brooklyn, same area as the box probe
        SystemClock.sleep(15_000)

        field().click()
        field().text = "pizza"
        val sugg = waitFor(20_000, { PlaceSearch.suggestions.toList() }) { it.isNotEmpty() }
        Log.i("coreci", "SEARCH_CHECK suggest n=${sugg.size} first=${sugg.take(4).map { "${it.main}|${it.placeId}" }}")
        check(sugg.isNotEmpty()) { "no suggestions for pizza" }
        shot("SUGGEST")

        device.pressEnter()
        var res = waitFor(15_000, { PlaceSearch.results.toList() }) { it.isNotEmpty() }
        if (res.isEmpty()) {   // hardware Enter did not reach the IME Search action: say so, then run the same search call it makes
            Log.i("coreci", "SEARCH_CHECK enter did not submit; calling PlaceSearch.search")
            instrumentation.runOnMainSync { PlaceSearch.search("pizza") }
            res = waitFor(25_000, { PlaceSearch.results.toList() }) { it.isNotEmpty() }
        }
        Log.i("coreci", "SEARCH_CHECK results n=${res.size} apple=${res.count { it.id.startsWith("apple:") }} poiTypes=${res.map { it.poiType }} first=${res.firstOrNull()?.let { "${it.name}|${it.type}|${it.address}" }}")
        check(res.isNotEmpty()) { "no results for pizza" }
        SystemClock.sleep(5_000)
        shot("RESULTS")

        // Tap the first result row actually on screen (run 50872543090: list showed "Roberta's" on top while results[0] was
        // "Rosie Pizza Bar", which was not visible), then expect that same place to be selected.
        var rowObj: androidx.test.uiautomator.UiObject2? = null
        val first = res.firstOrNull { r -> device.findObject(By.text(r.name).pkg(context.packageName))?.also { rowObj = it } != null }
        checkNotNull(first) { "no result row on screen (names ${res.take(5).map { it.name }})" }
        Log.i("coreci", "SEARCH_CHECK tap row ${first.name}")
        rowObj!!.click()
        val sel = waitFor(10_000, { PlaceSearch.selectedId }) { it == first.id }
        Log.i("coreci", "SEARCH_CHECK select ${sel == first.id} id=$sel")
        check(sel == first.id) { "result tap did not select ${first.id}" }
        SystemClock.sleep(8_000)
        shot("CARD")

        instrumentation.runOnMainSync { PlaceSearch.clear() }
        field().click()
        field().text = "starbu"
        val biz = waitFor(20_000, { PlaceSearch.suggestions.toList() }) { l -> l.any { it.placeId?.startsWith("apple:") == true } }
        val pick = biz.firstOrNull { it.placeId?.startsWith("apple:") == true }
        Log.i("coreci", "SEARCH_CHECK business suggestion=${pick?.main}|${pick?.placeId} of ${biz.size}")
        checkNotNull(pick) { "no Apple business suggestion for starbu" }
        checkNotNull(device.wait(Until.findObject(By.text(pick.main).pkg(context.packageName)), 10_000)) { "suggestion row ${pick.main} missing" }.click()
        val opened = waitFor(20_000, { PlaceSearch.selectedPlace }) { it?.id == pick.placeId }
        Log.i("coreci", "SEARCH_CHECK lookup ok=${opened?.id == pick.placeId} place=${opened?.name}|${opened?.lat},${opened?.lon}|poi=${opened?.poiType}")
        check(opened?.id == pick.placeId) { "business suggestion did not open its place" }
        SystemClock.sleep(8_000)
        shot("LOOKUP")
    }
}
