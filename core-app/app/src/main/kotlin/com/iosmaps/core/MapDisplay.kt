package com.iosmaps.core

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.iosmaps.rea.DistanceUnits

/**
 * MapDisplay — the three map display options (owner 2026-12-23: "the floating toggles, put them in the settings page").
 * Purpose: one shared state for "3D buildings", "Satellite" and "Lanes & crosswalks", which used to be floating platform
 * Switches over the map (MainActivity CoreScreen) and now live in Profile > Preferences > Map (rea/ProfileSheet.kt).
 * Contract: same storage as before (prefs "map-display": "oblique", "satellite", "markings") and the same native calls the
 * switches made; CoreScreen restores the saved values once before the map surface exists (restore) and reads [oblique] for
 * the guidance camera. Compose state, UI thread only. Verification: CI tests flip these through the real Preferences rows.
 */
object MapDisplay {
    private const val PREFS = "map-display"
    var oblique by mutableStateOf(false); private set
    var satellite by mutableStateOf(false); private set
    var markings by mutableStateOf(true); private set
    /** "Place Icons" (owner 2026-12-24 "a settin to turn on an off ico"): shops, stations and other places of the map. Prefs key "placeIcons". */
    var placeIcons by mutableStateOf(true); private set
    fun restorePlaceIcons(on: Boolean) { placeIcons = on; NativeCore.setPlaceIcons(on) }
    fun setPlaceIcons(ctx: Context, on: Boolean) {
        placeIcons = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("placeIcons", on).apply()
        NativeCore.setPlaceIcons(on)
    }
    /** "Map while zooming" (owner 2026-12-25 "Maybe switch between an se which bes"): how old map pieces give way to new ones. The place in
     *  this list is the number the native map knows (ZoomChange in tile_fade.hpp). Prefs key "zoomChange". */
    val zoomChanges = listOf("Fade small pieces" to "The way it was before", "Fade whole tiles" to "A fast zoom skips the steps in between",
        "Fade all together" to "Waits until all new tiles are there, like Google Maps", "Fade one by one" to "Each new tile as soon as it is there, like MapLibre")
    var zoomChange by mutableStateOf(1); private set
    fun restoreZoomChange(change: Int) { zoomChange = change.coerceIn(zoomChanges.indices); NativeCore.setZoomChange(zoomChange) }
    fun setZoomChange(ctx: Context, change: Int) {
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putInt("zoomChange", change).apply()
        restoreZoomChange(change)
    }
    /** "Building lines" (owner 2026-12-25): thin grey outlines around the buildings of the flat map. Off as on the iPhone. Prefs key "buildingLines". */
    var buildingLines by mutableStateOf(false); private set
    fun restoreBuildingLines(on: Boolean) { buildingLines = on; NativeCore.setBuildingLines(on) }
    fun setBuildingLines(ctx: Context, on: Boolean) {
        buildingLines = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("buildingLines", on).apply()
        NativeCore.setBuildingLines(on)
    }
    /** "Indoor maps" (owner 2026-12-25): floor plans with the floor button, zoomed in on airports, malls and stations. Prefs key "indoor". */
    var indoor by mutableStateOf(true); private set
    fun restoreIndoor(on: Boolean) { indoor = on; NativeCore.setIndoor(on) }
    fun setIndoor(ctx: Context, on: Boolean) {
        indoor = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("indoor", on).apply()
        NativeCore.setIndoor(on)
    }
    /** "Hiking map" (owner 2026-12-25): Apple's height lines with their numbers, from zoom 13 where Apple has them. Prefs key "hiking". */
    var hiking by mutableStateOf(false); private set
    fun restoreHiking(on: Boolean) { hiking = on; NativeCore.setHiking(on, DistanceUnits.imperial()) }
    fun setHiking(ctx: Context, on: Boolean) {
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("hiking", on).apply()
        restoreHiking(on)
    }
    /** "New land position" (owner 2026-12-25): far zoomed out the land stays in place while zooming; off = as it was before. Prefs key "exactGlobe". */
    var exactGlobe by mutableStateOf(true); private set
    fun restoreExactGlobe(on: Boolean) { exactGlobe = on; NativeCore.setExactGlobe(on) }
    fun setExactGlobe(ctx: Context, on: Boolean) {
        exactGlobe = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("exactGlobe", on).apply()
        NativeCore.setExactGlobe(on)
    }
    /** "Status box" (owner 2026-12-23: "a setting to turn off the floating box that shows the error"): the small black
     *  status/error text box at the top left of the map (MainActivity CoreStatus). Off = hidden. Prefs key "statusBox". */
    var statusBox by mutableStateOf(false); private set

    /** Values read from storage at start-up (CoreScreen); the caller already applied them to the native core. */
    fun restore(markings: Boolean, oblique: Boolean, satellite: Boolean, statusBox: Boolean = false) {
        this.markings = markings; this.oblique = oblique; this.satellite = satellite; this.statusBox = statusBox
    }

    fun setStatusBox(ctx: Context, on: Boolean) {
        statusBox = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("statusBox", on).apply()
    }

    fun setOblique(ctx: Context, on: Boolean) {
        oblique = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("oblique", on).apply()
        NativeCore.setOblique(on)
        NativeCore.setBuildings3d(on)
    }

    fun setSatellite(ctx: Context, on: Boolean) {
        satellite = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("satellite", on).apply()
        NativeCore.setSatellite(on)
    }

    fun setMarkings(ctx: Context, on: Boolean) {
        markings = on
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean("markings", on).apply()
        NativeCore.setMarkingsVisible(on)
    }
}
