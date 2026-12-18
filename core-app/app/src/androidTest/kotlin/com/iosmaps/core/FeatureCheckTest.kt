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
 * FeatureCheckTest — drives the owner's 2026-12-17/18 list through the real UI (UiAutomator injects real touches into the
 * app window): two-finger TILT (both fingers up together) and TWIST (rotate), the "Satellite" switch (real click) which with
 * the tilted camera shows Flyover, then pinching all the way out to the GLOBE (continent/ocean labels, lighting, poles).
 * A screenshot per step goes to /sdcard/Download/f-<step>.png and a logcat marker (tag coreci) separates the steps;
 * .github/scripts/feature_check.py pulls them and emulator.yml keeps them. Not a pass/fail on looks: a person (or Claude)
 * reads the pictures. The test fails only if a control is missing, an injection fails or the app process dies.
 * Run: am instrument -w -e class com.iosmaps.core.FeatureCheckTest com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner
 */
@RunWith(AndroidJUnit4::class)
class FeatureCheckTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val device = UiDevice.getInstance(instrumentation)
    private val context = instrumentation.targetContext

    private fun step(name: String, settleMs: Long) {
        SystemClock.sleep(settleMs)   // tiles / imagery / Flyover for the new view load and draw before the picture
        Log.i("coreci", "FEATURE_$name")
        device.executeShellCommand("screencap -p /sdcard/Download/f-$name.png")
        check(device.executeShellCommand("pidof ${context.packageName}").isNotBlank()) { "app process gone at $name" }
    }

    private fun mapBounds() = checkNotNull(device.wait(Until.findObject(By.desc("Map").pkg(context.packageName)), 30_000)) {
        "map surface not found (content description: Map)" }.visibleBounds

    private fun twoFinger(a0: Point, b0: Point, a1: Point, b1: Point, steps: Int = 60) {
        val map = device.findObject(UiSelector().description("Map").packageName(context.packageName))
        check(map.performTwoPointerGesture(a0, b0, a1, b1, steps)) { "two-finger injection failed" }
    }

    private fun switch(desc: String, on: Boolean) {
        val s = checkNotNull(device.wait(Until.findObject(By.desc(desc).pkg(context.packageName)), 10_000)) { "switch $desc missing" }
        if (s.isChecked != on) s.click()
    }

    // A system "isn't responding" dialog for ANOTHER app can hold focus for the whole run and hide the map from UiAutomator
    // (run 50215104806: the emulator's launcher ANR'd at boot, 17 s before our app started; same as
    // ReactiveCircus/android-emulator-runner#129). Tap its "Wait" button (AOSP app_anr_dialog.xml id android:id/aerr_wait)
    // like a person would, and wait until the dialog is really gone.
    private fun dismissSystemDialogs() {
        repeat(3) {
            val wait = device.wait(Until.findObject(By.res("android", "aerr_wait")), 3_000) ?: return
            Log.i("coreci", "FEATURE_DISMISS_ANR_DIALOG")
            wait.click()
            device.wait(Until.gone(By.res("android", "aerr_wait")), 5_000)
        }
    }

    // On any failure: a screenshot (f-FAIL.png) and the window tree in logcat (tag coreci, FAIL_TREE lines) show what
    // was on screen instead of the expected control.
    private fun recordFailure() {
        runCatching { device.executeShellCommand("screencap -p /sdcard/Download/f-FAIL.png") }
        runCatching {
            val out = java.io.ByteArrayOutputStream(); device.dumpWindowHierarchy(out)
            out.toString().chunked(3000).forEach { Log.i("coreci", "FAIL_TREE $it") }
            // Whole tree as a file too (logcat cut the 2026-12-18 port run's tree): the app's own files folder (no storage
            // permission needed); feature_check.py reads it with run-as (debug build) into capture/f-FAIL.xml.
            java.io.File(context.filesDir, "f-FAIL.xml").writeBytes(out.toByteArray())
        }
    }

    @Test
    fun ownerList() = try { tour() } catch (t: Throwable) { recordFailure(); throw t }

    private fun tour() {
        dismissSystemDialogs()
        context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        mapBounds()
        switch("Satellite", false)
        switch("3D buildings", false)
        step("START", 40_000)

        // Two-finger tilt: both fingers side by side move up together (camera.cpp Two::Tilt), twice for a strong pitch.
        var b = mapBounds()
        val cx = b.centerX(); val cy = b.centerY(); val dx = b.width() / 5; val dy = b.height() / 6
        repeat(2) { twoFinger(Point(cx - dx, cy + dy), Point(cx + dx, cy + dy), Point(cx - dx, cy - dy), Point(cx + dx, cy - dy)) }
        step("TILT", 30_000)

        // Twist: fingers on a horizontal line turn ~40 degrees about the centre (Two::PinchRotate).
        b = mapBounds()
        val r = b.width() / 4
        twoFinger(Point(cx - r, cy), Point(cx + r, cy), Point(cx - (r * 0.77).toInt(), cy + (r * 0.64).toInt()),
            Point(cx + (r * 0.77).toInt(), cy - (r * 0.64).toInt()))
        step("TWIST", 20_000)

        // Satellite on (real click on the platform Switch): imagery, and with the tilted camera the Flyover photo city.
        switch("Satellite", true)
        step("SATELLITE_FLYOVER", 60_000)
        step("SATELLITE_FLYOVER_LATER", 30_000)

        // Back to the map, then pinch all the way out to the globe (pitch and heading settle back above the tilt limit).
        switch("Satellite", false)
        repeat(8) {
            b = mapBounds()
            twoFinger(Point(cx - b.width() * 2 / 5, cy), Point(cx + b.width() * 2 / 5, cy), Point(cx - b.width() / 20, cy),
                Point(cx + b.width() / 20, cy), 40)
            SystemClock.sleep(1500)
        }
        step("GLOBE", 40_000)
        step("GLOBE_LATER", 20_000)
    }
}
