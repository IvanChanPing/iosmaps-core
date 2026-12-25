package com.iosmaps.core

import android.content.Context
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.ViewTreeObserver

/** Purpose: prevent the first Activity frame from publishing the grey status-only shell while preferences load.
 * Invocation: MainActivity before setContent, including Activity recreation; MapSurface releases it after the
 * existing native presentation/framework transparent-region handshake. Contract: UI-thread ownership, one gate
 * per window, removed on ready/destroy; no disk/GPU work, waits, snapshots or tile-readiness dependency.
 * AOSP dispatchOnPreDraw calls every listener even when cancelled, so SurfaceView still creates its surface.
 * Visual: the window's first app frame contains the map and its controls together.
 * Verification: Actions immediate/recreated toggle PNGs; CI39's real RGB48 frame reproduces the earlier gap. */
internal class FirstMapDraw(private val root: View) {
    private var released=false
    private var blockedLogged=false
    private val listener=ViewTreeObserver.OnPreDrawListener {
        val draw=released||root.visibility!=View.VISIBLE||root.windowVisibility!=View.VISIBLE
        if(!draw&&!blockedLogged){blockedLogged=true;NativeCore.log("window first map draw held")}
        // Compose lays out a node added inside an already-sized parent only from dispatchDraw (AndroidComposeView
        // scheduleMeasureAndLayout -> invalidate()), and a cancelled draw never reaches it: the map AndroidView stayed 0x0,
        // its Surface was never created and this hold never released (emu run 50879934082). onLayout also runs Compose's
        // measureAndLayout, so keep layout going while drawing is held (OnPreDrawListener docs allow a new layout here).
        if(!draw)root.requestLayout()
        draw
    }
    init { root.viewTreeObserver.addOnPreDrawListener(listener) }
    fun ready() {
        if(released)return
        close()
        root.invalidate()
        NativeCore.log("window first map draw ready")
    }
    fun close() {
        released=true
        root.viewTreeObserver.takeIf { it.isAlive }?.removeOnPreDrawListener(listener)
    }
}

/** Purpose: publish the window and its native map together after creation/resize, retaining the previous window frame.
 * Invocation: CoreScreen's AndroidView; touches/accessibility stay in that existing host.
 * Contract: native presentation alone is insufficient: SurfaceView also posts its transparent-region update to UI.
 * Cancel parent drawing until that update has run; SurfaceView's own pre-draw still creates the native surface.
 * FirstMapDraw covers the earlier asynchronous shell; this later listener also catches redraws armed by SurfaceView.
 * No blocking UI call, frame copy, snapshot, fade, readiness timer or change to tile/cache ownership.
 * Visual: old map remains until the new map/window can be composed together.
 * Verification: Actions immediate toggle/recreate PNGs, including retained CI36's RGB48 grey-frame regression. */
internal class MapSurface(context: Context,private val firstMapReady: () -> Unit) : SurfaceView(context), SurfaceHolder.Callback2 {
    // UI-thread state only; the worker captures an immutable generation and posts its completion back to UI.
    private var generation = 0L
    private var frameReady = false
    private var observer: ViewTreeObserver? = null
    private val beforeWindowDraw = ViewTreeObserver.OnPreDrawListener {
        frameReady || visibility != VISIBLE || windowVisibility != VISIBLE
    }

    init { holder.addCallback(this) }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow() // registers SurfaceView's surface-creation pre-draw before our draw gate
        frameReady = false
        observer = viewTreeObserver.also { it.addOnPreDrawListener(beforeWindowDraw) }
        displays.registerDisplayListener(displayChanged, null)
        saver = power.isPowerSaveMode
        context.registerReceiver(saverChanged, android.content.IntentFilter(android.os.PowerManager.ACTION_POWER_SAVE_MODE_CHANGED))
        saveWindow()
        current = java.lang.ref.WeakReference(this)
    }

    override fun onDetachedFromWindow() {
        ++generation
        frameReady = false
        displays.unregisterDisplayListener(displayChanged)
        context.unregisterReceiver(saverChanged)
        saver = false
        saveWindow()
        observer?.takeIf { it.isAlive }?.removeOnPreDrawListener(beforeWindowDraw)
        observer = null
        super.onDetachedFromWindow()
    }

    override fun surfaceCreated(holder: SurfaceHolder) { frameReady = false }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        NativeCore.surface(holder.surface, width, height)
        chooseRate()
    }

    // Pictures a second (owner 2026-12-24 "90 hz shoul be max", then "allow variabl fps"): up to 90 from the touch until the map stands still
    // again, otherwise the phone chooses (OnePlus: 60) and a still map draws nothing. A display that runs faster than 90 is asked for 90.
    // Battery saver on (owner 2026-12-25 "60 FPS max wit bat sav on"): 60 for the whole app. Android itself mostly holds the display at 60 then;
    // where it does not, the window asks for 60 and the map draws no more than 60 (core.cpp maxPictures).
    private var asked = 0f
    private var saver = false
    private val power = context.getSystemService(android.os.PowerManager::class.java)
    private val saverChanged = object : android.content.BroadcastReceiver() {
        override fun onReceive(c: Context, intent: android.content.Intent) {
            saver = power.isPowerSaveMode
            NativeCore.log("battery saver on=$saver")
            saveWindow()
            chooseRate()
        }
    }
    /** The window's own wish: the display's 60 Hz while battery saver is on, else none (0, as Android sets it). */
    private fun saveWindow() {
        var c: Context? = context
        while (c is android.content.ContextWrapper && c !is android.app.Activity) c = c.baseContext
        val window = (c as? android.app.Activity)?.window ?: return
        val want = if (saver) display?.supportedModes?.map { it.refreshRate }?.firstOrNull { it in 59f..61f } ?: 0f else 0f
        if (window.attributes.preferredRefreshRate != want) window.attributes = window.attributes.apply { preferredRefreshRate = want }
    }
    private var handMoves = false
    private var fastDisplay = false
    private fun chooseRate() {
        val rate = display?.refreshRate ?: return
        NativeCore.setMaxPictures(if (saver && rate > 61f) 60 else 0)
        val surface = holder.surface
        if (rate > 91f) fastDisplay = true
        val want = if (saver) 60f else if (handMoves || fastDisplay) 90f else 0f   // 0 = no wish
        if (want == asked || !surface.isValid) return
        asked = want
        surface.setFrameRate(want, android.view.Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        NativeCore.log("display runs at $rate Hz, map asks for ${want.toInt()}")
    }
    companion object {
        private var current = java.lang.ref.WeakReference<MapSurface>(null)
        /** UI thread: a finger moves the map, or the map stands still again. */
        fun moving(on: Boolean) { current.get()?.let { if (it.handMoves != on) { it.handMoves = on; it.chooseRate() } } }
    }
    private val displays = context.getSystemService(android.hardware.display.DisplayManager::class.java)
    private val displayChanged = object : android.hardware.display.DisplayManager.DisplayListener {
        override fun onDisplayAdded(id: Int) = Unit
        override fun onDisplayRemoved(id: Int) = Unit
        override fun onDisplayChanged(id: Int) { if (id == display?.displayId) { NativeCore.log("display now ${display?.refreshRate} Hz"); chooseRate() } }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        asked = 0f
        ++generation
        frameReady = false
        NativeCore.surfaceGone() // Android requires the renderer's actual release before this callback returns
    }

    override fun surfaceRedrawNeeded(holder: SurfaceHolder) = Unit // supported API31+ uses the async override

    override fun surfaceRedrawNeededAsync(holder: SurfaceHolder, drawingFinished: Runnable) {
        // Only redraw-needed arms the gate: Android can report surfaceChanged without requesting a redraw.
        // A newer callback invalidates an older completion even when both refer to the same Surface.
        val expected = ++generation
        frameReady = false
        NativeCore.redrawSurface(Runnable {
            // This framework callback may await a BLAST transaction, so it remains on the redraw worker.
            // Its performDrawFinished UI task is queued BEFORE our post, preserving the transparent-region ordering.
            drawingFinished.run()
            post {
                if (expected == generation && isAttachedToWindow) {
                    frameReady = true
                    invalidate()
                    firstMapReady()
                    NativeCore.log("surface window ready generation=$expected")
                }
            }
        })
    }
}
