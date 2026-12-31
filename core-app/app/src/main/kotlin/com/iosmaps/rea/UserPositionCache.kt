package com.iosmaps.rea

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.os.Bundle
import android.os.Looper
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

internal enum class PositionAvailability { Inactive, Loading, PermissionRequired, Unavailable, Ready }

/**
 * Purpose: supply the existing place distance, Directions origin and Look Around entry with a memory-only fix.
 * Invocation: MainActivity starts/stops this owner with its foreground lifecycle and binds position to userProvider.
 * Contract: last-known provider reads run on IO, passive callbacks run on main and never initiate active GPS fixes.
 * Epoch checks reject old seed replies after stop/restart; elapsed realtime prevents a seed overwriting a newer fix.
 * Permission changes clear cached precision before re-reading. No polling, persistent location storage or coordinates
 * in diagnostics. Existing DiagLog auto-uploads bounded failure messages. Calls to this owner are main-thread only.
 * Visual: Directions can distinguish initial loading, denied permission and no fix; other consumers retain nullable position.
 * Verification: source/API contract and Kotlin syntax checks; device permission/lifecycle acceptance pending.
 */
internal class UserPositionCache(context: Context) {
    private val app = context.applicationContext
    private val manager = app.getSystemService(LocationManager::class.java)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var seed: Job? = null
    private var listener: LocationListener? = null
    private var started = false
    private var epoch = 0L
    private var precision = 0
    private var latestElapsedNanos = Long.MIN_VALUE
    var position by mutableStateOf<Pair<Double, Double>?>(null)
        private set
    // Purpose/Contract: main-thread readiness accompanies the same cache, not a second location service.
    // Invocation: lifecycle, seed completion and accept; observed by MainActivity only while STARTED.
    // Verification: source ordering reviewed; real permission/provider transitions remain unverified.
    var availability by mutableStateOf(PositionAvailability.Inactive)
        private set

    fun start() {
        if (started) return
        started = true
        refreshPermission()
    }

    /** Purpose/Contract: rebind after the existing permission dialog; never keep an old fine fix after downgrade. */
    @SuppressLint("MissingPermission") // permission checked before subscription; revocation races are caught
    fun refreshPermission() {
        if (!started) return
        val requestEpoch = ++epoch
        seed?.cancel()
        unregister()
        val currentPrecision = when {
            granted(Manifest.permission.ACCESS_FINE_LOCATION) -> 2
            granted(Manifest.permission.ACCESS_COARSE_LOCATION) -> 1
            else -> 0
        }
        if (currentPrecision != precision || currentPrecision == 0) clearPosition()
        precision = currentPrecision
        if (precision == 0) { availability = PositionAvailability.PermissionRequired; return }
        if (manager == null) { availability = PositionAvailability.Unavailable; return }
        val observer = object : LocationListener {
            override fun onLocationChanged(location: Location) {
                if (started && epoch == requestEpoch) accept(location)
            }
            override fun onProviderEnabled(provider: String) {
                if (started && epoch == requestEpoch) seedFromProviders(requestEpoch)
            }
            override fun onProviderDisabled(provider: String) {
                if (started && epoch == requestEpoch) {
                    clearPosition()
                    seedFromProviders(requestEpoch)
                }
            }
            @Deprecated("Status callback is unused; retained for the API 26 LocationListener contract")
            override fun onStatusChanged(provider: String?, status: Int, extras: Bundle?) = Unit
        }
        try {
            // Passive delivery adds no active fix request. Callback only stores a pair; no network work here.
            manager.requestLocationUpdates(LocationManager.PASSIVE_PROVIDER, 0L, 0f, observer, Looper.getMainLooper())
            listener = observer
        } catch (e: SecurityException) {
            DiagLog.post("location cache passive denied: ${e.javaClass.simpleName}")
        } catch (e: IllegalArgumentException) {
            DiagLog.post("location cache passive unavailable: ${e.javaClass.simpleName}")
        }
        seedFromProviders(requestEpoch)
    }

    /** Purpose: one asynchronous seed per lifecycle/provider change, with explicit loading/completion state.
     * Invocation: start, permission recovery and provider changes. Contract: old jobs cannot publish into a new
     * epoch; completion rechecks permission and preserves a newer passive fix. No fix is not permission denial.
     * Verification: source ordering reviewed; runtime permission/provider races remain unverified. */
    @SuppressLint("MissingPermission")
    private fun seedFromProviders(requestEpoch: Long) {
        seed?.cancel()
        if (position == null) availability = PositionAvailability.Loading
        seed = scope.launch {
            val newest = withContext(Dispatchers.IO) {
                try {
                    manager?.getProviders(true)?.mapNotNull { provider ->
                        try { manager.getLastKnownLocation(provider) } catch (_: SecurityException) { null }
                    }?.maxByOrNull { it.elapsedRealtimeNanos }
                } catch (e: SecurityException) {
                    DiagLog.post("location cache seed denied: ${e.javaClass.simpleName}")
                    null
                }
            }
            if (started && requestEpoch == epoch) {
                if (!granted(Manifest.permission.ACCESS_FINE_LOCATION) && !granted(Manifest.permission.ACCESS_COARSE_LOCATION)) {
                    clearPosition()
                    availability = PositionAvailability.PermissionRequired
                } else {
                    newest?.let(::accept)
                    availability = if (position == null) PositionAvailability.Unavailable else PositionAvailability.Ready
                }
            }
        }
    }

    /** Existing explicit recenter already obtains a fix; share it without another provider read. */
    fun accept(location: Location) {
        if (!started || precision == 0 || location.elapsedRealtimeNanos < latestElapsedNanos) return
        latestElapsedNanos = location.elapsedRealtimeNanos
        position = location.latitude to location.longitude
        availability = PositionAvailability.Ready
    }

    fun stop() {
        started = false
        epoch++
        seed?.cancel()
        seed = null
        unregister()
        clearPosition()
        availability = PositionAvailability.Inactive
    }

    fun close() {
        stop()
        scope.cancel()
    }

    private fun unregister() {
        listener?.let { manager?.removeUpdates(it) }
        listener = null
    }

    private fun clearPosition() {
        position = null
        latestElapsedNanos = Long.MIN_VALUE
    }

    private fun granted(permission: String) =
        ContextCompat.checkSelfPermission(app, permission) == PackageManager.PERMISSION_GRANTED
}
