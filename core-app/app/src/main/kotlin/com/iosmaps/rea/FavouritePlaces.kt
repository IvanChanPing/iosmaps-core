package com.iosmaps.rea

import android.content.Context
import androidx.compose.runtime.mutableStateListOf
import org.json.JSONArray
import org.json.JSONObject

/**
 * Purpose: local favourites identified by place ID, preserving the complete existing PlaceResult record.
 * Invocation: MainActivity loads before composition; the place-card star toggles; the home list opens by ID.
 * Contract: main-thread state, one JSON snapshot per preference write, existing SharedPreferences/apply pattern.
 * No account sync or new storage framework. Duplicate names remain distinct; toggling removes only the same ID.
 * Visual: selected star and a Favourites list when nonempty.
 * Verification: source/syntax review; Android persistence/restart and real UI acceptance pending.
 */
object FavouritePlaces {
    private const val PREFS = "com.iosmaps.rea.favourites"
    private const val KEY = "places"
    private val entries = mutableStateListOf<PlaceResult>()
    val items: List<PlaceResult> get() = entries

    fun load(context: Context) {
        val array = JSONArray(context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY, "[]"))
        entries.clear()
        for (i in 0 until array.length()) {
            val item = array.getJSONObject(i)
            entries.add(PlaceResult(item.getString("id"), item.getString("name"),
                item.optString("address").takeIf { it.isNotEmpty() }, item.optString("type").takeIf { it.isNotEmpty() },
                item.getDouble("lat"), item.getDouble("lon")))
        }
    }

    fun contains(id: String) = entries.any { it.id == id }

    fun toggle(context: Context, place: PlaceResult) {
        if (contains(place.id)) entries.removeAll { it.id == place.id } else entries.add(0, place)
        val array = JSONArray()
        entries.forEach { p ->
            array.put(JSONObject().put("id", p.id).put("name", p.name).put("address", p.address)
                .put("type", p.type).put("lat", p.lat).put("lon", p.lon))
        }
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY, array.toString()).apply()
    }
}
