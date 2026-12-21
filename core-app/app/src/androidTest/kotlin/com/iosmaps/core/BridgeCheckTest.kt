package com.iosmaps.core

import android.content.Intent
import android.os.SystemClock
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.Until
import org.junit.Test
import org.junit.runner.RunWith

/**
 * BridgeCheckTest — owner 2026-12-21 "Brid road stil missin" / "Not fingr tilt but 3d butto": opens the Queensboro Bridge
 * Manhattan end exactly where the owner's screenshot was (camera centre world 0.2945564, 0.3758119, zoom 18.4, from the
 * phone log), then taps the real round "3D mode" glass button (MapChrome PitchButton, the iOS-style 2D/3D circle on the left)
 * and takes screenshots: flat, 3D, 3D turned to the owner's heading, and 3D one zoom out. Screenshots
 * /sdcard/Download/f-BRIDGE_<step>.png (pulled by .github/scripts/feature_check.py, CHECK=bridge). Not a pass/fail on looks:
 * Claude reads the pictures; the test fails only if a control is missing or the app process dies.
 * Run: am instrument -w -e class com.iosmaps.core.BridgeCheckTest com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner
 */
@RunWith(AndroidJUnit4::class)
class BridgeCheckTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val device = UiDevice.getInstance(instrumentation)
    private val context = instrumentation.targetContext

    // Same settle-then-screencap step as FeatureCheckTest (tiles for the new view load and draw before the picture).
    private fun step(name: String, settleMs: Long) {
        SystemClock.sleep(settleMs)
        Log.i("coreci", "FEATURE_BRIDGE_$name")
        device.executeShellCommand("screencap -p /sdcard/Download/f-BRIDGE_$name.png")
        check(device.executeShellCommand("pidof ${context.packageName}").isNotBlank()) { "app process gone at $name" }
    }

    private fun switch(desc: String, on: Boolean) {
        val s = checkNotNull(device.wait(Until.findObject(By.desc(desc).pkg(context.packageName)), 10_000)) { "switch $desc missing" }
        if (s.isChecked != on) s.click()
    }

    private fun fly(zoom: Double, bearing: Double, tilt: Double, wx: Double = 0.2945564, wy: Double = 0.3758119) {
        // Camera centre (Mercator world 0..1) -> degrees. Default = owner's Queensboro camera.
        val lon = wx * 360.0 - 180.0
        val lat = Math.toDegrees(Math.atan(Math.sinh(Math.PI * (1 - 2 * wy))))
        instrumentation.runOnMainSync { NativeCore.flyTo(lat, lon, zoom, bearing, tilt, 0.0) }
    }
    // Centre of tile z17 x/y in Mercator world units.
    private fun tileCentre(x: Int, y: Int) = Pair((x + 0.5) / 131072.0, (y + 0.5) / 131072.0)

    private fun recordFailure() {
        runCatching { device.executeShellCommand("screencap -p /sdcard/Download/f-BRIDGE_FAIL.png") }
        runCatching {
            val out = java.io.ByteArrayOutputStream(); device.dumpWindowHierarchy(out)
            java.io.File(context.filesDir, "f-FAIL.xml").writeBytes(out.toByteArray())
        }
    }

    @Test
    fun queensboroWith3dButton() = try { tour() } catch (t: Throwable) { recordFailure(); throw t }

    private fun tour() {
        context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        checkNotNull(device.wait(Until.findObject(By.desc("Map").pkg(context.packageName)), 30_000)) { "map surface not found" }
        switch("Satellite", false)
        switch("3D buildings", false)   // the debug switch stays OFF, as on the owner's phone
        step("START", 30_000)
        fly(18.4, 0.0, 0.0)
        step("FLAT", 30_000)
        // The real round glass button: content description "3D mode" while flat (MapChrome pitchAccessibility).
        val button = checkNotNull(device.wait(Until.findObject(By.desc("3D mode").pkg(context.packageName)), 10_000)) { "3D button missing" }
        button.click()
        step("3D", 30_000)
        fly(18.4, 280.0, Double.NaN)   // owner's screenshot heading (compass north to the left), tilt kept
        step("3D_TURNED", 25_000)
        fly(17.4, Double.NaN, Double.NaN)
        step("3D_Z17", 25_000)
        // Owner 2026-12-21 9:19 "Stil height prob" views (3D button still on): East River steel bridge landmark at tile
        // 17/38601/49276 (zoom 19.97, north up), and the sidewalk trees at 17/38605/49258 (zoom 20.4).
        val river = tileCentre(38601, 49276)
        fly(19.97, 0.0, Double.NaN, river.first, river.second)
        step("RIVER", 30_000)
        val trees = tileCentre(38605, 49258)
        fly(20.4, 330.0, Double.NaN, trees.first, trees.second)
        step("TREES", 25_000)
    }
}
