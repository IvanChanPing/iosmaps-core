package com.iosmaps.core

import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.Until

/**
 * MapSettingsUi — test helper for the map display switches ("3D buildings", "Satellite", "Lanes & crosswalks"), which moved
 * from floating switches over the map to Profile > Preferences > Map (owner 2026-12-23). Real touches only: the round person
 * button in the search bar (described "Appearance: …"), the "Preferences" row, the switch row, then Back twice (page, sheet).
 */
object MapSettingsUi {
    private fun open(device: UiDevice, pkg: String) {
        val avatar = checkNotNull(device.wait(Until.findObject(By.descStartsWith("Appearance:").pkg(pkg)), 15_000)) { "profile button missing" }
        avatar.click()
        val prefs = checkNotNull(device.wait(Until.findObject(By.text("Preferences").pkg(pkg)), 10_000)) { "Preferences row missing" }
        prefs.click()
        check(device.wait(Until.hasObject(By.desc("Lanes & crosswalks").pkg(pkg)), 10_000)) { "Map switches not on the Preferences page" }
    }

    private fun close(device: UiDevice, pkg: String) {
        device.pressBack()   // Preferences page -> profile main page
        check(device.wait(Until.hasObject(By.text("Preferences").pkg(pkg)), 10_000)) { "profile main page did not return" }
        device.pressBack()   // close the profile sheet
        check(device.wait(Until.gone(By.text("Preferences").pkg(pkg)), 10_000)) { "profile sheet did not close" }
    }

    /** Turns the named switch on or off and returns to the map. */
    fun set(device: UiDevice, pkg: String, desc: String, on: Boolean) {
        open(device, pkg)
        val row = checkNotNull(device.findObject(By.desc(desc).pkg(pkg))) { "switch $desc missing" }
        if (row.isChecked != on) row.click()
        check(device.wait(Until.hasObject(By.desc(desc).checked(on).pkg(pkg)), 10_000)) { "switch $desc did not become $on" }
        close(device, pkg)
    }

    /** Reads the named switch's state from the Preferences page and returns to the map. */
    fun isOn(device: UiDevice, pkg: String, desc: String): Boolean {
        open(device, pkg)
        val on = checkNotNull(device.findObject(By.desc(desc).pkg(pkg))) { "switch $desc missing" }.isChecked
        close(device, pkg)
        return on
    }
}
