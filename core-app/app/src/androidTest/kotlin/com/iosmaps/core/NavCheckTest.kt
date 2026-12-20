package com.iosmaps.core

import android.content.Intent
import android.os.SystemClock
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.Until
import com.iosmaps.core.nav.NavTrip
import org.junit.Test
import org.junit.runner.RunWith

/**
 * NavCheckTest — a live trip on the emulator, through the real nav screen (2026-12-19 nav port check).
 * feature_check.py (CHECK=nav) grants location + notifications and keeps feeding the emulator GPS a fix at the test app's
 * demo origin (Mission St at 5th St, SF) every second. The test opens the app, starts a trip to Pier 39 the way Directions
 * GO does (NavTrip.start: C++ session -> Apple directions -> route following), then uses the nav screen with real taps:
 * tray open, Overview, Voice Controls, End Route. Screenshot per step: /sdcard/Download/f-NAV_<step>.png, logcat tag coreci.
 * Fails if a control is missing, the trip never gets a route (no "End Route"/metrics after 90 s) or the app dies.
 * Run: am instrument -w -e class com.iosmaps.core.NavCheckTest com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner
 */
@RunWith(AndroidJUnit4::class)
class NavCheckTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val device = UiDevice.getInstance(instrumentation)
    private val context = instrumentation.targetContext

    private fun step(name: String, settleMs: Long) {
        SystemClock.sleep(settleMs)
        Log.i("coreci", "NAV_$name phase=${NavTrip.state.value?.phase} routeVersion=${NavTrip.state.value?.routeVersion}")
        device.executeShellCommand("screencap -p /sdcard/Download/f-NAV_$name.png")
        check(device.executeShellCommand("pidof ${context.packageName}").isNotBlank()) { "app process gone at $name" }
    }

    private fun tap(desc: String) {
        val o = checkNotNull(device.wait(Until.findObject(By.desc(desc).pkg(context.packageName)), 15_000)) { "control '$desc' missing" }
        o.click()
    }

    private fun recordFailure() {
        runCatching { device.executeShellCommand("screencap -p /sdcard/Download/f-NAV_FAIL.png") }
        runCatching {
            val out = java.io.ByteArrayOutputStream(); device.dumpWindowHierarchy(out)
            java.io.File(context.filesDir, "f-FAIL.xml").writeBytes(out.toByteArray())
        }
    }

    @Test
    fun liveTrip() = try { trip() } catch (t: Throwable) { recordFailure(); throw t }

    private fun trip() {
        context.startActivity(Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        checkNotNull(device.wait(Until.findObject(By.desc("Map").pkg(context.packageName)), 30_000)) { "map surface not found" }
        step("MAP", 15_000)
        // Exercise the real building depth buffer while the nav camera owns the pitch.
        val buildings = checkNotNull(device.wait(Until.findObject(By.desc("3D buildings").pkg(context.packageName)), 10_000))
        if (!buildings.isChecked) buildings.click()
        check(device.wait(Until.hasObject(By.desc("3D buildings").checked(true)), 10_000))
        instrumentation.runOnMainSync { NavTrip.start(context, 37.8087, -122.4098, "Pier 39") }
        // the trip must get a route: phase GUIDING (or ARRIVED) within 90 s
        val until = SystemClock.uptimeMillis() + 90_000
        while (SystemClock.uptimeMillis() < until) {
            val p = NavTrip.state.value?.phase
            if (p == "GUIDING" || p == "ARRIVED") break
            SystemClock.sleep(1000)
        }
        step("GUIDING", 10_000)
        check(NavTrip.state.value?.phase in setOf("GUIDING", "ARRIVED", "REROUTING")) { "no route: phase=${NavTrip.state.value?.phase} fail=${NavTrip.state.value?.failReason}" }
        step("FOLLOW", 10_000)
        checkFollowPosition()
        check(!device.hasObject(By.desc("3D buildings").pkg(context.packageName))) { "Browse controls cover guidance" }
        tap("Overview Mode"); step("OVERVIEW", 6_000)
        tap("Turn-by-Turn Mode"); step("BACK_TO_FOLLOW", 6_000)
        checkFollowPosition()
        tap("Expand route steps"); step("STEP_LIST", 3_000)
        tap("Collapse route steps"); step("STEP_LIST_CLOSED", 3_000)
        // tray: tap its metrics row to show the rows and End Route
        val arrival = checkNotNull(device.wait(Until.findObject(By.text("arrival").pkg(context.packageName)), 10_000)) { "tray metrics missing" }
        arrival.click(); step("TRAY_OPEN", 3_000)
        val voice = By.text("Voice Controls").pkg(context.packageName)
        checkNotNull(device.wait(Until.findObject(voice), 5_000)) { "Voice Controls row missing" }.click()
        // The title also exists in the tray. Check a sheet-only action before the slow screenshot.
        val settings = By.text("More Settings").pkg(context.packageName)
        check(device.wait(Until.hasObject(settings), 5_000)) { "Voice Controls sheet did not open" }
        step("VOICE_CONTROLS", 0)
        // Back after automatic dismissal exits the activity. Observe dismissal instead.
        check(device.wait(Until.gone(settings), 10_000)) { "Voice Controls did not auto-close" }
        val end = device.wait(Until.findObject(By.text("End Route").pkg(context.packageName)), 10_000)
            ?: run { device.wait(Until.findObject(By.text("arrival").pkg(context.packageName)), 5_000)?.click(); device.wait(Until.findObject(By.text("End Route").pkg(context.packageName)), 10_000) }
        checkNotNull(end) { "End Route missing" }.click()
        step("ENDED", 5_000)
        check(NavTrip.state.value?.ended == true) { "trip not ended after End Route" }
        check(device.wait(Until.hasObject(By.desc("3D buildings").pkg(context.packageName)), 10_000)) {
            "Browse controls did not return after End Route"
        }
    }

    private fun checkFollowPosition() {
        val status = checkNotNull(NavTrip.state.value?.status) { "Missing guidance position" }
        val position = doubleArrayOf(status.getDouble("lat"), status.getDouble("lng"))
        val xy = FloatArray(2)
        val frame = NativeCore.project(position, xy)
        val camera = NativeCore.mapCamera()
        check(camera[5] > 0.0) { "Follow camera stayed flat with buildings enabled" }
        check(frame > 0 && xy[0] in 0f..camera[6].toFloat() && xy[1] in 0f..camera[7].toFloat()) {
            "Follow position outside map on frame $frame at ${xy.contentToString()}"
        }
    }
}
