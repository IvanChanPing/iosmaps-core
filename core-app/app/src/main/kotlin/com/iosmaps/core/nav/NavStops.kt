package com.iosmaps.core.nav

import android.content.Context
import android.os.Handler
import android.os.Looper
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import com.iosmaps.core.R
import com.iosmaps.rea.AppleSearch
import com.iosmaps.rea.DiagLog
import com.iosmaps.rea.MapsTypography
import com.iosmaps.rea.PlaceResult
import com.iosmaps.rea.PlaceSearch
import com.iosmaps.rea.PlaceSuggestion
import com.iosmaps.rea.RecentSearches
import com.iosmaps.rea.coordinatesOf
import com.iosmaps.rea.placeGlyph

/**
 * NavStops — search and choose a place while navigating (owner 2026-12-24 "in nav search and select must work").
 *
 *  stopSearchSheet — white sheet over the lower 82 % of the trip screen: "Add Stop", grey search field, then six kinds of places and
 *                    the recent places; while typing Apple's suggestions; after a search the places Apple found near the car.
 *  stopPlaceCard   — white card at the bottom for one place: badge, name, kind and distance, address, blue "Add Stop" capsule. Also
 *                    opened by a tap on a place on the map (ReaActivity).
 * Flow: tray > Add Stop > [show]; a chosen place > [choose]; its button > [add] > NavTrip.addStop: Apple plans the route through it.
 * Search data: AppleSearch (the requests of the browse search), kept apart from PlaceSearch so the browse map keeps its own results.
 * All state is main thread only; the newest request wins ([asked]). Logs ("iosnav stop ...") hold counts, never what was typed.
 * Status: the look is OURS (iOS's own sheet was not captured); on a phone UNVERIFIED.
 */
internal object NavStops {
    var open by mutableStateOf(false); private set
    var place by mutableStateOf<PlaceResult?>(null); private set
    var query by mutableStateOf(""); private set
    /** "Searching…", "No Results" or "Search failed" under the field. */
    var note by mutableStateOf<String?>(null); private set
    val suggestions = mutableStateListOf<PlaceSuggestion>()
    val results = mutableStateListOf<PlaceResult>()
    private val main = Handler(Looper.getMainLooper())
    private var asked = 0
    private var fromSearch = false

    /** The car's place as (lat, lng), or null before the first fix. */
    fun car(): Pair<Double, Double>? = NavTrip.state.value?.status?.let { it.optDouble("lat") to it.optDouble("lng") }?.takeIf { it.first.isFinite() && it.second.isFinite() }
    private fun around(): AppleSearch.Region? = car()?.let { (la, lo) -> AppleSearch.Region(la - 0.055, lo - 0.055, la + 0.055, lo + 0.055) } ?: PlaceSearch.viewport()

    fun show() { reset(); open = true; DiagLog.post("iosnav stop search open") }
    fun close() { if (open || place != null) DiagLog.post("iosnav stop search close"); reset() }
    private fun reset() { asked++; open = false; place = null; query = ""; note = null; fromSearch = false; suggestions.clear(); results.clear() }

    /** Runs [work] off the main thread; [done] gets its answer (null = failed) unless something newer was asked meanwhile. */
    private fun <R> ask(work: () -> R?, done: (R?) -> Unit) {
        val mine = ++asked
        Thread({
            val r = runCatching(work).onFailure { DiagLog.post("iosnav stop search error ${it.javaClass.simpleName}") }.getOrNull()
            main.post { if (mine == asked) done(r) }
        }, "NavStops").start()
    }

    fun typed(text: String) {
        if (text == query) return
        query = text; note = null; results.clear()
        val mine = ++asked; val q = text.trim()
        if (q.isEmpty()) { suggestions.clear(); return }
        main.postDelayed({
            if (mine == asked) {
                val near = around()
                ask({ AppleSearch.autocomplete(q, near) }) { entries ->
                    val rows = PlaceSearch.suggestionsOf(entries)
                    DiagLog.post("iosnav stop suggestions n=${rows.size} ok=${entries != null}")
                    suggestions.clear(); suggestions.addAll(rows)
                }
            }
        }, 250)
    }

    fun search(text: String) {
        val q = text.trim(); if (q.isEmpty()) return
        query = text; note = "Searching…"; suggestions.clear(); results.clear()
        val near = around()
        ask({ AppleSearch.search(q, near) }) { reply ->
            val found = reply?.places.orEmpty()
            DiagLog.post("iosnav stop search n=${found.size} ok=${reply != null}")
            note = if (reply == null) "Search failed" else if (found.isEmpty()) "No Results" else null
            results.addAll(found)
            if (found.size == 1) choose(found[0])   // an address: nothing to pick from
        }
    }

    fun pick(s: PlaceSuggestion) = openId(s.placeId, s.main, s.full)

    /** A suggestion or a recent place: by its point, by Apple's id, else (an address, "search for ...", an older Google id) by its words. */
    fun openId(id: String?, name: String, words: String) {
        coordinatesOf(id)?.let { (la, lo) -> choose(PlaceResult(id!!, name, null, null, la, lo)); return }
        val muid = AppleSearch.muidOf(id) ?: return search(words)
        note = "Searching…"
        ask({ AppleSearch.lookup(muid) }) { p ->
            DiagLog.post("iosnav stop lookup ok=${p != null}")
            note = if (p == null) "Search failed" else null
            if (p != null) choose(p)
        }
    }

    /** A tap on a place on the map during a trip; only while there is a trip to add it to. */
    fun fromMap(muid: Long, name: String, lat: Double, lon: Double) {
        val s = NavTrip.state.value
        if (s == null || s.stepsOnly || s.phase !in listOf("GUIDING", "REROUTING", "AT_STOP")) { DiagLog.post("iosnav stop map tap ignored phase=${s?.phase}"); return }
        ask({ PlaceSearch.placeAt(muid, name, lat, lon) }) { p -> if (p != null) { fromSearch = false; open = false; place = p } }
    }

    fun choose(p: PlaceResult) { asked++; fromSearch = open; note = null; open = false; place = p; DiagLog.post("iosnav stop place card") }
    /** X or Back on the card: back to the list it came from, or to the map. */
    fun back() { asked++; place = null; if (fromSearch) open = true }
    fun add() { val p = place ?: return; NavTrip.addStop(p.lat, p.lon, p.name); close() }
}

private val KINDS = listOf("Gas Stations" to R.drawable.ios_poi_fuel, "Restaurants" to R.drawable.ios_poi_restaurant, "Coffee" to R.drawable.ios_poi_cafe,
    "Parking" to R.drawable.ios_poi_parking, "Groceries" to R.drawable.ios_poi_grocery, "Pharmacies" to R.drawable.ios_poi_pharmacy)
private val FIELD = Color(0x1F767680)

/** "0.4 mi" from the car, or null before the first fix. */
private fun away(ctx: Context, p: PlaceResult): String? = NavStops.car()?.let { (la, lo) -> formatDistance(ctx, hav(la, lo, p.lat, p.lon)) }

/** One 60 dp row: round badge, name, grey second line. */
@Composable
private fun StopRow(badge: Int, name: String, second: String?, label: Color, secondary: Color, tint: Color? = null, onTap: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(60.dp).clickable(onClick = onTap).padding(horizontal = 20.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(36.dp), contentAlignment = Alignment.Center) {
            Image(painterResource(badge), null, Modifier.size(if (tint == null) 36.dp else 20.dp), colorFilter = tint?.let { ColorFilter.tint(it) })
        }
        Column(Modifier.weight(1f).padding(start = 12.dp)) {
            T(name, 17f, label)
            if (!second.isNullOrBlank()) T(second, 14f, secondary)
        }
    }
}

/** stopSearchSheet — see the file header. */
@Composable
internal fun StopSearchSheet(night: Boolean, label: Color, secondary: Color) {
    val ctx = LocalContext.current; val focus = LocalFocusManager.current
    BackHandler(enabled = NavStops.open) { NavStops.close() }
    Column(Modifier.fillMaxWidth().fillMaxHeight(0.82f).clip(RoundedCornerShape(topStart = 38.dp, topEnd = 38.dp)).background(if (night) Color(0xFF1C1C1E) else Color.White)
        .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { focus.clearFocus() }.padding(top = 20.dp)) {
        Row(Modifier.padding(horizontal = 20.dp), verticalAlignment = Alignment.CenterVertically) {
            T("Add Stop", 28f, label, FontWeight.Bold, Modifier.weight(1f))
            CloseX(42.2.dp, FIELD, label) { NavStops.close() }
        }
        // searchField — grey capsule, magnifier, "Search Maps"
        Row(Modifier.padding(horizontal = 20.dp, vertical = 14.dp).fillMaxWidth().height(48.dp).clip(RoundedCornerShape(24.dp)).background(FIELD).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            Image(painterResource(R.drawable.sf_magnifyingglass), null, Modifier.size(18.dp), colorFilter = ColorFilter.tint(secondary))
            Box(Modifier.weight(1f).padding(start = 8.dp), contentAlignment = Alignment.CenterStart) {
                if (NavStops.query.isEmpty()) T("Search Maps", 17f, secondary)
                BasicTextField(NavStops.query, NavStops::typed, Modifier.fillMaxWidth(), singleLine = true, cursorBrush = SolidColor(Color(0xFF007AFF)),
                    textStyle = TextStyle(fontFamily = MapsTypography.family, fontSize = pt(17f), color = label),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                    keyboardActions = KeyboardActions(onSearch = { focus.clearFocus(); NavStops.search(NavStops.query) }))
            }
            if (NavStops.query.isNotEmpty()) CloseX(24.dp, FIELD, secondary) { NavStops.typed("") }
        }
        NavStops.note?.let { T(it, 17f, secondary, modifier = Modifier.padding(horizontal = 20.dp, vertical = 8.dp)) }
        LazyColumn(Modifier.fillMaxWidth().weight(1f).imePadding().navigationBarsPadding()) {
            if (NavStops.results.isNotEmpty()) items(NavStops.results) { p ->
                StopRow(placeGlyph(p.type, p.poiType), p.name, listOfNotNull(away(ctx, p), p.address).joinToString(" · "), label, secondary) { focus.clearFocus(); NavStops.choose(p) }
            } else if (NavStops.suggestions.isNotEmpty()) items(NavStops.suggestions) { s ->
                val words = s.placeId == null   // an address or "search for ...": magnifier instead of a place badge
                StopRow(if (words) R.drawable.sf_magnifyingglass else R.drawable.ios_poi_generic, s.main, s.secondary, label, secondary, if (words) secondary else null) { focus.clearFocus(); NavStops.pick(s) }
            } else if (NavStops.query.isBlank()) {
                items(KINDS) { (name, badge) -> StopRow(badge, name, null, label, secondary) { focus.clearFocus(); NavStops.search(name) } }
                val recent = RecentSearches.items.filter { it.placeId != null }.take(10)
                if (recent.isNotEmpty()) item { T("Recents", 20f, label, FontWeight.Bold, Modifier.padding(start = 20.dp, top = 18.dp, bottom = 6.dp)) }
                items(recent) { r -> StopRow(R.drawable.ios_poi_generic, r.label, null, label, secondary) { NavStops.openId(r.placeId, r.label, r.label) } }
            }
        }
    }
}

/** stopPlaceCard — see the file header. */
@Composable
internal fun StopPlaceCard(place: PlaceResult, night: Boolean, label: Color, secondary: Color, ctx: Context) {
    BackHandler(enabled = NavStops.place != null) { NavStops.back() }
    val shape = RoundedCornerShape(38.dp)
    Column(Modifier.fillMaxWidth().shadow(12.dp, shape).clip(shape).background(if (night) Color(0xFF1C1C1E) else Color.White)
        .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {}.padding(20.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Image(painterResource(placeGlyph(place.type, place.poiType)), null, Modifier.size(44.dp))
            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                T(place.name, 22f, label, FontWeight.Bold, maxLines = 2)
                T(listOfNotNull(place.type, away(ctx, place)).joinToString(" · "), 15f, secondary)
            }
            CloseX(42.2.dp, FIELD, label) { NavStops.back() }
        }
        place.address?.let { T(it, 15f, secondary, modifier = Modifier.padding(top = 10.dp), maxLines = 2) }
        Box(Modifier.padding(top = 16.dp).fillMaxWidth().height(56.dp).clip(RoundedCornerShape(28.dp)).background(Color(0xFF007AFF)).clickable { NavStops.add() }, contentAlignment = Alignment.Center) {
            T("Add Stop", 20f, Color.White, FontWeight.Bold)
        }
    }
}
