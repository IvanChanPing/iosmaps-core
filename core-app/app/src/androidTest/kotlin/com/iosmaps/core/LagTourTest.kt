package com.iosmaps.core

import android.content.Intent
import android.graphics.Point
import android.os.SystemClock
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.UiSelector
import androidx.test.uiautomator.Until
import org.junit.Test
import org.junit.runner.RunWith

/**
 * LagTourTest — the "find the lag" run (owner 2026-12-18 "run iOS cor on emul to fin lag"). After the first tiles load it
 * logs coreci LAG_START, then keeps the map busy with real touches (UiAutomator injects them into the app window):
 * fast pans, pinching out to the globe and back in, a two-finger tilt and twist, pans while tilted; then LAG_END.
 * .github/scripts/feature_check.py (CHECK=lag) starts the simpleperf CPU profile when LAG_START appears, so the profile
 * covers only this busy window. The app's own per-second lines (vk record breakdown labelPrepareMs, vk stage wall ms,
 * frames ... hitches) land in the same logcat. Emulator = software Vulkan: GPU timings are not phone timings; the CPU
 * profile (which functions take the time) is what this run is for.
 * Run: am instrument -w -e class com.iosmaps.core.LagTourTest com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner
 */
@RunWith(AndroidJUnit4::class)
class LagTourTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val device = UiDevice.getInstance(instrumentation)
    private val context = instrumentation.targetContext

    // Same as FeatureCheckTest: a boot-time "isn't responding" dialog of another app can hide the map (run 50215104806).
    private fun dismissSystemDialogs() {
        repeat(3) {
            val wait = device.wait(Until.findObject(By.res("android", "aerr_wait")), 3_000) ?: return
            wait.click()
            device.wait(Until.gone(By.res("android", "aerr_wait")), 5_000)
        }
    }

    private fun mapBounds() = checkNotNull(device.wait(Until.findObject(By.desc("Map").pkg(context.packageName)), 30_000)) {
        "map surface not found (content description: Map)" }.visibleBounds

    private fun twoFinger(a0: Point, b0: Point, a1: Point, b1: Point, steps: Int) {
        val map = device.findObject(UiSelector().description("Map").packageName(context.packageName))
        check(map.performTwoPointerGesture(a0, b0, a1, b1, steps)) { "two-finger injection failed" }
    }

    private fun switch(desc: String, on: Boolean) {
        val s = checkNotNull(device.wait(Until.findObject(By.desc(desc).pkg(context.packageName)), 10_000)) { "switch $desc missing" }
        if (s.isChecked != on) s.click()
    }

    private fun alive(at: String) =
        check(device.executeShellCommand("pidof ${context.packageName}").isNotBlank()) { "app process gone at $at" }

    @Test
    fun lagTour() {
        dismissSystemDialogs()
        context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        mapBounds()
        switch("Satellite", false)
        switch("3D buildings", false)
        SystemClock.sleep(30_000)   // first tiles in before the profile window opens
        val b = mapBounds()
        val cx = b.centerX(); val cy = b.centerY(); val w = b.width(); val h = b.height()
        Log.i("coreci", "LAG_START")
        Log.i("coreci", "LAG_STEP pans")
        repeat(3) {
            device.swipe(cx + w / 3, cy, cx - w / 3, cy, 20); SystemClock.sleep(600)
            device.swipe(cx, cy + h / 4, cx, cy - h / 4, 20); SystemClock.sleep(600)
        }
        Log.i("coreci", "LAG_STEP zoom_out_to_globe")
        repeat(7) {
            twoFinger(Point(cx - w * 2 / 5, cy), Point(cx + w * 2 / 5, cy), Point(cx - w / 20, cy), Point(cx + w / 20, cy), 30)
            SystemClock.sleep(500)
        }
        alive("globe")
        Log.i("coreci", "LAG_STEP zoom_back_in")
        repeat(7) {
            twoFinger(Point(cx - w / 20, cy), Point(cx + w / 20, cy), Point(cx - w * 2 / 5, cy), Point(cx + w * 2 / 5, cy), 30)
            SystemClock.sleep(500)
        }
        Log.i("coreci", "LAG_STEP tilt_twist")
        val dx = w / 5; val dy = h / 6
        repeat(2) { twoFinger(Point(cx - dx, cy + dy), Point(cx + dx, cy + dy), Point(cx - dx, cy - dy), Point(cx + dx, cy - dy), 40) }
        val r = w / 4
        twoFinger(Point(cx - r, cy), Point(cx + r, cy), Point(cx - (r * 0.77).toInt(), cy + (r * 0.64).toInt()),
            Point(cx + (r * 0.77).toInt(), cy - (r * 0.64).toInt()), 40)
        Log.i("coreci", "LAG_STEP tilted_pans")
        repeat(3) {
            device.swipe(cx + w / 3, cy, cx - w / 3, cy, 20); SystemClock.sleep(600)
            device.swipe(cx - w / 3, cy + h / 5, cx + w / 3, cy - h / 5, 20); SystemClock.sleep(600)
        }
        SystemClock.sleep(3_000)
        Log.i("coreci", "LAG_END")
        alive("end")
    }
}
