package com.iosmaps.core.nav

import org.json.JSONArray
import org.json.JSONObject

/**
 * NavModel — the trip's routes as Kotlin values, parsed once per route version from the C++ routes JSON
 * (NativeCore.navRoutes = apple_directions compact JSON: the fields the test app's NavRoute.parse read). Used by the nav
 * screen (NavScreen) and the map layer (NavMapLayer). Immutable; built on the main thread when the route version changes.
 */
class NavModel(val version: Int, val routes: List<Route>) {
    val route: Route? get() = routes.firstOrNull()
    val alternates: List<Route> get() = routes.drop(1)

    class Route(val name: String, val distanceMeters: Double, val expectedTimeSec: Int, val lat: DoubleArray, val lng: DoubleArray,
                val steps: List<Step>, val signals: List<DoubleArray>, val cameraMarks: List<DoubleArray>,   // cameraMarks: apple_directions.cpp, 4 numbers each
                val next: List<Route>,   // the stretches after the next stop
                val traffic: IntArray?) {
        val size get() = lat.size
        /** Metres from the start at every point (WGS84, like Apple's traffic offsets). */
        val along: DoubleArray by lazy {
            val step = FloatArray(1)
            DoubleArray(size).also { a -> for (i in 1 until size) { android.location.Location.distanceBetween(lat[i - 1], lng[i - 1], lat[i], lng[i], step); a[i] = a[i - 1] + step[0] } }
        }
    }
    class Step(val maneuver: String, val names: List<String>, val sign: String, val list: String, val exit: String,
               val distanceMeters: Double, val endIndex: Int, val lanes: List<LaneSet>, val signs: List<SignEvent>,
               val maneuverNumber: Int, val endsOnFreeway: Boolean, val toFreeway: Boolean,
               val turnStartMeters: Double)   // from the start of the route: where the turn begins, NaN = Apple did not say
    /** Lane arrows valid between start and end metres before the maneuver; lanes left to right. */
    class LaneSet(val type: String, val start: Int, val end: Int, val lanes: List<Lane>)
    class Lane(val ok: Boolean, val arrows: List<String>)
    /** iOS sign text for a distance window (GuidanceEvent.signGuidance); start == end == 0 = whole step. */
    class SignEvent(val start: Int, val end: Int, val rank: Int, val title: String?, val detail: String, val arrow: String,
                    val shields: Map<String, Pair<String, String>>)

    companion object {
        fun parse(version: Int, j: JSONObject): NavModel {
            val rs = j.optJSONArray("routes") ?: JSONArray()
            return NavModel(version, List(rs.length()) { route(rs.getJSONObject(it)) })
        }
        private fun strings(a: JSONArray?) = if (a == null) emptyList() else List(a.length()) { a.optString(it) }
        private fun JSONObject.str(k: String) = if (isNull(k)) "" else optString(k, "")
        private fun route(r: JSONObject): Route {
            val pl = r.optJSONArray("polyline") ?: JSONArray()
            val lat = DoubleArray(pl.length()) { pl.getJSONArray(it).getDouble(0) }
            val lng = DoubleArray(pl.length()) { pl.getJSONArray(it).getDouble(1) }
            val st = r.optJSONArray("steps") ?: JSONArray()
            val sg = r.optJSONArray("signals") ?: JSONArray()
            val cf = r.optJSONArray("cameraMarks") ?: JSONArray()
            return Route(r.str("name"), r.optDouble("distanceMeters", 0.0), r.optInt("expectedTime"), lat, lng,
                List(st.length()) { step(st.getJSONObject(it)) },
                List(sg.length()) { i -> sg.getJSONArray(i).let { a -> DoubleArray(a.length()) { a.optDouble(it) } } },
                List(cf.length()) { i -> cf.getJSONArray(i).let { a -> DoubleArray(a.length()) { a.optDouble(it) } } },
                r.optJSONArray("next").let { a -> List(a?.length() ?: 0) { route(a!!.getJSONObject(it)) } }, trafficOf(r))
        }
        /** Apple's traffic along a route: class (0 dark red, 1 red, 2 yellow, else free) and first metre, in pairs; null = nothing slow. */
        fun trafficOf(r: JSONObject): IntArray? {
            val c = r.optJSONArray("trafficColors") ?: return null; val o = r.optJSONArray("trafficColorOffsets") ?: return null
            val n = minOf(c.length(), o.length())
            if ((0 until n).none { c.optInt(it, 4) in 0..2 }) return null
            return IntArray(2 * n) { if (it % 2 == 0) c.optInt(it / 2, 4) else o.optInt(it / 2) }
        }
        private fun step(o: JSONObject): Step {
            val ls = o.optJSONArray("lanes") ?: JSONArray()
            val ss = o.optJSONArray("signs") ?: JSONArray()
            return Step(o.str("maneuver"), strings(o.optJSONArray("names")), o.str("sign"), o.str("list"), o.str("exit"),
                o.optDouble("distanceMeters", 0.0), o.optInt("endIndex", -1),
                List(ls.length()) { i ->
                    val x = ls.getJSONObject(i); val la = x.optJSONArray("lanes") ?: JSONArray()
                    LaneSet(x.str("type"), x.optInt("start"), x.optInt("end"),
                        List(la.length()) { k -> la.getJSONObject(k).let { Lane(it.optBoolean("ok"), strings(it.optJSONArray("arrows"))) } })
                },
                List(ss.length()) { i ->
                    val x = ss.getJSONObject(i)
                    val sh = x.optJSONObject("shields")
                    val map = HashMap<String, Pair<String, String>>()
                    if (sh != null) for (k in sh.keys()) {
                        val v = sh.opt(k)
                        when (v) {
                            is JSONArray -> map[k] = v.optString(0) to v.optString(1)
                            is JSONObject -> map[k] = v.optString("text") to v.optString("type")
                            else -> map[k] = v.toString() to ""
                        }
                    }
                    SignEvent(x.optInt("start"), x.optInt("end"), x.optInt("rank"), if (x.isNull("title")) null else x.optString("title"),
                        x.str("detail"), x.str("arrow"), map)
                },
                o.optInt("maneuverNumber"), o.optBoolean("endsOnFreeway"), o.optBoolean("toFreeway"), o.optDouble("maneuverStartCm", Double.NaN) / 100)
        }
    }
}

/** iOS maneuver type -> the arrow outlines we have (test app IosNavView.arrowFor; STAND-IN sharing for slight turns etc.). */
fun arrowFor(maneuverIn: String): String {
    val m = maneuverIn.replace("STEP_MANEUVER_TYPE_", "")
    return when {
        m.startsWith("ARRIVE") || m.startsWith("WAYPOINT_STOP") -> "arrival"
        m.contains("U_TURN") -> "uturn_rhd0"
        m == "RESUME_ROUTE" -> "proceed"
        m == "SLIGHT_LEFT_TURN" -> "merge_left"
        m == "SLIGHT_RIGHT_TURN" -> "merge_right"
        m == "HIGHWAY_OFF_RAMP_LEFT" -> "exit_left"
        m == "OFF_RAMP" || m == "HIGHWAY_OFF_RAMP_RIGHT" -> "exit_right"
        m == "KEEP_LEFT" || m == "CHANGE_HIGHWAY_LEFT" -> "merge_left"
        m == "KEEP_RIGHT" || m == "CHANGE_HIGHWAY_RIGHT" || m == "ON_RAMP" -> "merge_right"
        m.contains("LEFT") -> "left"
        m.contains("RIGHT") -> "right"
        m.startsWith("START_ROUTE") || m == "LEAVE_ORIGIN" -> "start"
        else -> "straight"
    }
}

/** Lane arrow kind (test app IosNavView.laneArrow). */
fun laneArrow(c: String): String = when {
    c.contains("UTURN") || c.contains("U_TURN") -> "uturn_rhd0"
    c.contains("LEFT") -> if (c.contains("SLIGHT")) "merge_left" else "left"
    c.contains("RIGHT") -> if (c.contains("SLIGHT")) "merge_right" else "right"
    else -> "straight"
}

/** Road text of a step (test app IosNavView.fromReal): first name, else sign, else list; "Exit N · " in front of exits. */
fun roadFor(s: NavModel.Step): String {
    val road = s.names.firstOrNull() ?: s.sign.ifEmpty { s.list }
    return if (s.exit.isNotEmpty()) "Exit ${s.exit} · $road" else road
}

/** Haversine metres (NavEngine.hav). */
fun hav(la1: Double, lo1: Double, la2: Double, lo2: Double): Double {
    val r = 6371008.8
    val p1 = Math.toRadians(la1); val p2 = Math.toRadians(la2)
    val dp = p2 - p1; val dl = Math.toRadians(lo2 - lo1)
    val a = Math.sin(dp / 2).let { it * it } + Math.cos(p1) * Math.cos(p2) * Math.sin(dl / 2).let { it * it }
    return 2 * r * Math.asin(Math.min(1.0, Math.sqrt(a)))
}
