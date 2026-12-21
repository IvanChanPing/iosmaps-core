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
        // Owner 2026-12-21 "highway icons wrong and too many": iOS sim run 50792429493 at 40.70,-74.07 shows 0 shields at
        // iOS z10 and 6 at z11. Flat, 3D off. Item 15 (2026-12-21 14:59Z): measured our zoom = iOS maps:// z - 1.0 (Disney Store-RiseNY
        // 182.4 pt at iOS z19, 364.7 pt at z20, 196 dp at our 18.1), not + 0.1, so iOS z10/z11 = our 9.0/10.0.
        fly(9.0, 0.0, 0.0, 0.29425, 0.3760277)
        step("SHIELDS_Z10", 30_000)
        fly(10.0, 0.0, 0.0, 0.29425, 0.3760277)
        step("SHIELDS_Z11", 30_000)
        // Item 13 (2026-12-21 18:05Z): same view as the hand-driven iOS sim "New York, NY" city card
        // (sim-art/live-20261221/ios_nyc_city_shields.jpg, ~11 shields): Newark-JFK 217 pt of 402 pt -> our zoom 9.6,
        // centre shifted south so the "New York" label sits where iOS puts it above the place card.
        fly(9.6, 0.0, 0.0, 0.29443, 0.37636)
        step("SHIELDS_NYC_CITY", 30_000)
        // Owner 2026-12-21 "Do now" (alternate name spots): iOS sim N_midtown_z18 camera (40.7580,-73.9855, iOS z18 = our 17.0).
        fly(17.0, 0.0, 0.0, 0.2944847, 0.3758151)
        step("POI_Z18", 30_000)
        fly(18.4, 0.0, 0.0)
        step("FLAT2", 20_000)
        // The real round glass button: content description "3D mode" while flat (MapChrome pitchAccessibility).
        val button = checkNotNull(device.wait(Until.findObject(By.desc("3D mode").pkg(context.packageName)), 10_000)) { "3D button missing" }
        button.click()
        step("3D", 30_000)
        fly(18.4, 280.0, Double.NaN)   // owner's screenshot heading (compass north to the left), tilt kept
        step("3D_TURNED", 25_000)
        fly(17.4, Double.NaN, Double.NaN)
        step("3D_Z17", 25_000)
        // Item 2 (#15 street-name tilt, 2026-12-21): same camera as iOS sim run 50827291716 W_timessq_3d_z19 (Times Square,
        // iOS z19 = our 18.0, north up, 3D button tilt kept) to compare how road names sit in the tilted view.
        fly(18.0, 0.0, Double.NaN, 0.2944847, 0.3758151)
        step("TIMESSQ_3D", 30_000)
        // Item 3 (#12 tree height, 2026-12-21): same camera as iOS sim run 50827297810 W_vondel_3d_z19 (Vondelpark
        // 52.3580,4.8686, iOS z19 = our 18.0, north up, 3D tilt kept): do the trees stand on the grass like iOS.
        fly(18.0, 0.0, Double.NaN, 0.5135239, 0.3286933)
        step("VONDEL_3D", 30_000)
        // Item 4 (#20 missing bridge, 2026-12-21): owner's Rehoboth DE 3D camera from the phone log (build 70b92ca
        // t=1159483483 gesture end centre 0.2913941,0.3832342, zoom 16.35, camera view pitch 45 bearing 14): Route 1
        // bridge over the canal and every street were missing although the style-66 tiles uploaded with road batches.
        fly(16.35, 14.0, 45.0, 0.2913941, 0.3832342)
        step("REHOBOTH_3D", 30_000)
        // Owner 2026-12-21 9:19 (01:19 UTC) "Stil height prob" views, exact cameras from the phone's uploaded log
        // (gesture end / camera view lines, build bbfddda): the Queensboro Bridge landmark over the East River
        // (centre 0.2945137,0.3759766, zoom 19.974, heading -32, tilt 74) and the sidewalk trees
        // (centre 0.2945502,0.3758100, zoom 20.436, heading 50.1, tilt 45).
        fly(19.974, -32.0, 74.0, 0.2945137, 0.3759766)
        step("RIVER", 30_000)
        fly(20.436, 50.1, 45.0, 0.2945502, 0.3758100)
        step("TREES", 25_000)
        // Owner 2026-12-21 10:51-10:52 UTC (build 355148c, round 3D button on, tilt 35 from the phone's camera view lines):
        // Greenwich Village street trees (centre 0.2944480,0.3759138 = 40.7311,-73.9988, zoom 20.551, heading 58.4) and
        // the Queensboro Bridge Manhattan end (centre 0.2945515,0.3758083, zoom 19.187, heading 112).
        fly(20.551, 58.4, 35.0, 0.2944480, 0.3759138)
        step("VILLAGE_TREES", 30_000)
        fly(19.187, 112.0, 35.0, 0.2945515, 0.3758083)
        step("QB_3DBUTTON", 30_000)
    }
}
