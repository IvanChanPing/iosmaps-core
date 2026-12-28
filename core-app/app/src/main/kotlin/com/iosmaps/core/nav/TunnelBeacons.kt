package com.iosmaps.core.nav

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.location.Location
import android.location.LocationManager
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import android.os.SystemClock
import androidx.core.content.ContextCompat
import com.iosmaps.core.NativeCore
import com.iosmaps.rea.DiagLog
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread
import org.json.JSONObject

/**
 * Where the car is in a tunnel, from the Bluetooth beacons on the walls (Waze Beacons: Eddystone UID frames, free for any app). iOS does
 * not use them (owner's wish 2026-12-28). Off by default, switch in the settings. Only during a car trip, only with the Bluetooth permission. While some are heard, once a second:
 * small_issues.rs beacon_position works out the position, which goes in like one from GPS. Everything else keeps the way it was: no
 * permission, Bluetooth off, nothing heard or nothing believable = no position from here, and the trip's own tunnel estimate runs (from the
 * last beacon, if there was one). A good GPS position always wins.
 * Switched off = a test in the background (owner 2026-12-28): the same listening, where Android allows it without asking (permission given
 * before, or Android 10 / 11), but the position is never touched. After a drive through a listed tunnel one word goes to a mailbox at ntfy.sh:
 * "yes" (the beacons fitted GPS at both ends, small_issues.rs tunnel_test) or "no". Nothing else, no place, no phone, no name.
 * Places: assets/tunnel-beacons.json, {"format":1,"beacons":[[number, lat, lng, source], ...]}, now New York's own list (MTA).
 * OPEN: that the MTA's number is the 6-byte number on the air (no real tunnel heard yet); a number not in the list does nothing.
 * Main thread only. Checked: listening and the frame between two emulators; the maths by the Rust tests; a real tunnel UNVERIFIED.
 */
@SuppressLint("MissingPermission")   // every scan call goes through allowed()
internal class TunnelBeacons(private val context: Context, private val onPosition: (Location) -> Unit) {
    private class Heard(val place: DoubleArray, var rssi: Int, var atMs: Long)

    private val main = Handler(Looper.getMainLooper())
    private val heard = HashMap<Long, Heard>()
    private val unknown = HashSet<Long>()
    private val given = ArrayDeque<DoubleArray>()   // our own positions: lat, lng, when (ms)
    private var last: Location? = null              // the position before, from anywhere
    private var gpsAtMs = 0L; private var gpsAccuracy = Float.MAX_VALUE
    private var beaconAtMs = 0L
    private var scanner: BluetoothLeScanner? = null
    private var retryAtMs = 0L
    private var positions = 0
    private var gate: String? = "not checked yet"
    private var ticking = false
    // the background test: the drive since the last good GPS
    private var gpsLast: Location? = null
    private var openAtMs = 0L
    private val passed = HashSet<Long>()
    private var first: DoubleArray? = null; private var latest: DoubleArray? = null   // our answers: lat, lng, when (ms)
    private var path = 0.0

    fun start() {
        active = this
        ContextCompat.registerReceiver(context, switched, IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED).apply { addAction(LocationManager.MODE_CHANGED_ACTION) },
            ContextCompat.RECEIVER_NOT_EXPORTED)
        look()
    }

    fun stop() {
        if (active !== this) return
        active = null; context.unregisterReceiver(switched)
        main.removeCallbacks(again); deaf()
        if (positions > 0) DiagLog.post("beacons off, positions given=$positions")
        heard.clear(); given.clear(); last = null; gpsAtMs = 0; beaconAtMs = 0; positions = 0; gpsLast = null; forget()
    }

    /** Every position Android gives. False = leave it out: beacons lead now and this one is a poor guess made without GPS. */
    fun real(l: Location): Boolean {
        val now = SystemClock.elapsedRealtime(); val accuracy = if (l.hasAccuracy()) l.accuracy else Float.MAX_VALUE
        if (isOn(context) && accuracy > GOOD_M && now - beaconAtMs < LEAD_MS && beaconAtMs > 0) return false
        if (accuracy <= USABLE_M) last = l
        if (accuracy <= GOOD_M) { judge(l, now); gpsLast = l; gpsAtMs = now; gpsAccuracy = accuracy; given.clear() }
        return true
    }

    /** Good GPS is back: was that a tunnel with listed beacons, and did they work? */
    private fun judge(back: Location, now: Long) {
        val before = gpsLast; val away = (now - gpsAtMs) / 1000.0
        if (before != null && away >= 15 && scanner != null && openAtMs <= gpsAtMs) {
            val f = first; val t = latest; val p = places(context).values
            val v = DoubleArray(13 + 2 * p.size)
            v[0] = before.latitude; v[1] = before.longitude; v[2] = back.latitude; v[3] = back.longitude; v[4] = away; v[5] = passed.size.toDouble()
            if (f != null && t != null) { v[6] = f[0]; v[7] = f[1]; v[8] = (f[2] - gpsAtMs) / 1000; v[9] = t[0]; v[10] = t[1]; v[11] = (now - t[2]) / 1000 }
            v[12] = path
            p.forEachIndexed { i, at -> v[13 + 2 * i] = at[0]; v[14 + 2 * i] = at[1] }
            NativeCore.uiPolicy(17, v).singleOrNull()?.let { send(if (it == 1.0) "yes" else "no") }
        }
        forget()
    }

    private fun forget() { passed.clear(); first = null; latest = null; path = 0.0 }

    private fun send(word: String) {
        DiagLog.post("beacon test: $word, beacons=${passed.size}")
        thread(name = "beacon-test", isDaemon = true) {
            repeat(5) { round ->
                if (round > 0) Thread.sleep(20_000L * round)   // the phone's connection comes back a little after the tunnel
                try {
                    val c = URL(MAILBOX).openConnection() as HttpURLConnection
                    c.requestMethod = "POST"; c.doOutput = true; c.connectTimeout = 8000; c.readTimeout = 8000
                    c.setRequestProperty("User-Agent", "app")   // Android's own one names the phone
                    c.outputStream.use { it.write(word.toByteArray()) }
                    val ok = c.responseCode == 200; c.disconnect()
                    if (ok) return@thread
                } catch (e: java.io.IOException) { DiagLog.post("beacon test not sent yet: ${e.javaClass.simpleName}") }
            }
        }
    }

    /** Android says that Bluetooth or location was switched on or off. */
    private val switched = object : BroadcastReceiver() { override fun onReceive(c: Context, i: Intent) = look() }
    private val again = Runnable { look() }

    /** Once a second, only while beacons are heard. */
    private val tick = object : Runnable {
        override fun run() { position(); if (heard.isEmpty()) ticking = false else main.postDelayed(this, 1000) }
    }

    /** The gate: what is missing in the app or on the phone, or null = beacons can be used. */
    private fun missing(): String? {
        val adapter = context.getSystemService(BluetoothManager::class.java)?.adapter
        return when {
            !wanted -> "no car trip"
            places(context).isEmpty() -> "no beacon list"
            !allowed(context) -> "no permission"
            adapter == null || !context.packageManager.hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE) -> "no Bluetooth on this phone"
            !adapter.isEnabled -> "Bluetooth is off"
            context.getSystemService(LocationManager::class.java)?.isLocationEnabled != true -> "location is off"
            SystemClock.elapsedRealtime() < retryAtMs -> "Android refused, trying again soon"
            else -> null
        }
    }

    /** Looks at the gate when a car trip starts, when the permission was answered and when Android says something was switched; never in between.
     *  Open: listen. Closed: stop listening; the trip's own estimate takes over by itself. */
    private fun look() {
        val now = SystemClock.elapsedRealtime()
        val why = missing()
        if (why != gate) { gate = why; DiagLog.post("beacons gate " + (why?.let { "closed: $it" } ?: "open")) }
        if (why != null) return deaf()
        if (scanner != null) return
        val s = context.getSystemService(BluetoothManager::class.java)?.adapter?.bluetoothLeScanner ?: return
        try {
            s.startScan(listOf(ScanFilter.Builder().setServiceUuid(SERVICE).build()),
                ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(), ears)
            scanner = s; openAtMs = now
        } catch (e: RuntimeException) { retryAtMs = now + RETRY_MS; main.postDelayed(again, RETRY_MS + 100); DiagLog.post("beacons: Android refused to listen ${e.javaClass.simpleName}: ${e.message}") }
    }

    private fun deaf() {
        val s = scanner ?: return
        scanner = null; heard.clear(); main.removeCallbacks(tick); ticking = false
        try { s.stopScan(ears) } catch (e: RuntimeException) { DiagLog.post("beacons: stop refused ${e.javaClass.simpleName}") }   // Bluetooth was switched off
    }

    private val ears = object : ScanCallback() {
        override fun onScanResult(type: Int, r: ScanResult) {
            val n = number(r.scanRecord?.getServiceData(SERVICE)) ?: return
            val place = places(context)[n]
            if (place == null) { if (unknown.size < 500 && unknown.add(n)) DiagLog.post("beacon $n heard, place unknown"); return }
            val at = r.timestampNanos / 1_000_000
            passed += n
            val h = heard[n]
            if (h == null) { heard[n] = Heard(place, r.rssi, at); DiagLog.post("beacon $n heard rssi=${r.rssi}") } else { h.rssi = r.rssi; h.atMs = at }
            if (!ticking) { ticking = true; main.postDelayed(tick, 200) }
        }
        override fun onScanFailed(error: Int) {
            scanner = null; retryAtMs = SystemClock.elapsedRealtime() + RETRY_MS; main.postDelayed(again, RETRY_MS + 100)   // Android allows 5 starts in 30 s
            DiagLog.post("beacons: listening failed, Android error $error")
        }
    }

    private fun position() {
        val now = SystemClock.elapsedRealtime()
        heard.values.removeAll { now - it.atMs > 5000 }
        val before = last ?: return
        if (heard.isEmpty() || now - gpsAtMs < LEAD_MS && gpsAccuracy <= GOOD_M) return
        val v = ArrayList<Double>()
        fun age(ms: Long) = (now - ms).coerceAtLeast(0) / 1000.0
        v += before.latitude; v += before.longitude; v += age(before.elapsedRealtimeNanos / 1_000_000); v += heard.size.toDouble()
        for (h in heard.values) { v += h.place[0]; v += h.place[1]; v += h.rssi.toDouble(); v += age(h.atMs) }
        for (g in given) { v += g[0]; v += g[1]; v += age(g[2].toLong()) }
        val p = NativeCore.uiPolicy(15, v.toDoubleArray())
        if (p.size != 4) return
        given += doubleArrayOf(p[0], p[1], now.toDouble()); while (given.size > 10) given.removeFirst()
        val l = Location(LocationManager.GPS_PROVIDER).apply {   // to the trip this is as good as GPS
            latitude = p[0]; longitude = p[1]; accuracy = ACCURACY_M
            time = System.currentTimeMillis(); elapsedRealtimeNanos = SystemClock.elapsedRealtimeNanos()
            // Not known yet (the first seconds): as before.
            if (p[2] >= 0) speed = p[2].toFloat() else if (before.hasSpeed()) speed = before.speed
            if (p[3] >= 0) bearing = p[3].toFloat() else if (before.hasBearing()) bearing = before.bearing
        }
        latest?.let { path += FloatArray(1).also { d -> Location.distanceBetween(it[0], it[1], p[0], p[1], d) }[0] }
        latest = doubleArrayOf(p[0], p[1], now.toDouble()); if (first == null) first = latest
        last = l; beaconAtMs = now
        if (++positions == 1) DiagLog.post("beacons give the position now")
        if (isOn(context)) onPosition(l)
    }

    companion object {
        private val SERVICE = ParcelUuid.fromString("0000feaa-0000-1000-8000-00805f9b34fb")
        private val NAME = byteArrayOf(0xED.toByte(), 0xE5.toByte(), 0xA7.toByte(), 0xB1.toByte(), 0x98.toByte(), 0x6E, 0x2B, 0xE4.toByte(), 0xCA.toByte(), 0x5A)
        // OURS: beacons hang about 30 m apart, so a position from them is about that good.
        private const val ACCURACY_M = 30f
        private const val GOOD_M = 20f      // real GPS under the open sky
        private const val USABLE_M = 200f   // worse than this says nothing about where a tunnel began
        private const val LEAD_MS = 3000L   // as long as the trip waits before its own estimate starts
        private const val RETRY_MS = 60_000L
        private const val MAILBOX = "https://ntfy.sh/tunnel-beacon-test-q7vk3m9x"   // read by the box, tunnel-beacons/results.py

        /** A car trip is running: listen. */
        var wanted = false
            set(value) { if (field != value) { field = value; active?.look() } }
        private var active: TunnelBeacons? = null

        /** The switch "Tunnel beacons" in the settings. Off until a real tunnel has shown that the numbers fit (owner 2026-12-28). */
        fun isOn(context: Context) = context.getSharedPreferences("tunnel-beacons", Context.MODE_PRIVATE).getBoolean("on", false)
        fun setOn(context: Context, on: Boolean) {
            context.getSharedPreferences("tunnel-beacons", Context.MODE_PRIVATE).edit().putBoolean("on", on).apply(); active?.look()
        }

        /** The permission was answered. */
        fun permissionAnswered() { active?.look() }
        private var asked = false
        @Volatile private var list: Map<Long, DoubleArray>? = null

        /** The list, read once; one that cannot be read is empty, which closes the gate. */
        private fun places(context: Context): Map<Long, DoubleArray> = list ?: try {
            val o = JSONObject(context.assets.open("tunnel-beacons.json").bufferedReader().use { it.readText() })
            require(o.getInt("format") == 1) { "unknown format" }
            val a = o.getJSONArray("beacons")
            List(a.length()) { a.getJSONArray(it) }.associate { it.getLong(0) to doubleArrayOf(it.getDouble(1), it.getDouble(2)) }
        } catch (e: Exception) { DiagLog.post("beacon list cannot be read: $e"); emptyMap() }.also { list = it }

        fun allowed(context: Context) =
            context.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED &&
                context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

        /** Ask for the permission now? Once per run of the app, and only for a route ([line] = lat, lng, lat, ...) that passes known beacons. */
        fun shouldAsk(context: Context, line: DoubleArray): Boolean {
            if (asked || !isOn(context) || allowed(context) || !context.packageManager.hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE)) return false
            val p = places(context).values
            val v = DoubleArray(1 + 2 * p.size + line.size); v[0] = p.size.toDouble()
            p.forEachIndexed { i, at -> v[1 + 2 * i] = at[0]; v[2 + 2 * i] = at[1] }
            line.copyInto(v, 1 + 2 * p.size)
            asked = NativeCore.uiPolicy(16, v).singleOrNull() == 1.0
            return asked
        }

        /** The beacon's own number in an Eddystone UID frame, or null when it is not from a tunnel beacon. */
        fun number(frame: ByteArray?): Long? {
            if (frame == null || frame.size < 18 || frame[0] != 0.toByte()) return null
            for (i in NAME.indices) if (frame[2 + i] != NAME[i]) return null
            var n = 0L
            for (i in 12 until 18) n = (n shl 8) or (frame[i].toLong() and 0xFF)
            return n
        }
    }
}
