package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.requiredSize
import androidx.compose.foundation.shape.CircleShape
import android.content.Context
import android.content.pm.PackageManager
import android.os.Handler
import android.os.Looper
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import java.net.HttpURLConnection
import java.net.URL
import org.json.JSONObject

/**
 * PlaceSearch — search results for the search field, backed by Google Places API (New) until the
 * iOS (Apple) data path works (user 2026-11-29: "use Google Maps SDK until we get iOS working").
 *
 * Flow (basic only):
 * - typing → MainScreen debounces 300 ms → [autocomplete] → suggestion rows (place name + address);
 * - keyboard Search key, a Recents row or a Find Nearby row → [search] (Text Search, up to 20) →
 *   result rows, plus red pins on the Google map and the camera fitted to them (MainActivity);
 * - tapping a suggestion → [pickSuggestion] → Place Details → selected place; tapping a result or a pin
 *   → [select] → camera zooms to it, its row is highlighted, the card drops to medium;
 * - X / Back (MainScreen.collapse) → [clear] → rows and pins removed.
 *
 * Contracts read 2026-11-29 (curl with the app's key from this box):
 * - POST places:autocomplete {input, locationBias.circle} → {suggestions:[{placePrediction:{placeId,
 *   text.text, structuredFormat.mainText.text, structuredFormat.secondaryText.text}}]} — no bias gave a
 *   Chicago result, so the map centre is always sent when known;
 * - POST places:searchText {textQuery, pageSize, locationBias} + X-Goog-FieldMask → {places:[{id,
 *   displayName.text, formattedAddress, location.latitude/longitude, primaryTypeDisplayName.text}]};
 *   no match → `{}` (no `places` key);
 * - GET places/{id} with the same field mask → one place object of the same shape.
 * Any field may be absent; non-200 replies are logged with the first 300 bytes and shown as a status.
 * Key: read at runtime from the manifest meta-data com.google.android.geo.API_KEY (same key the map uses).
 * Diagnostics: DiagLog (imelog/iosmaps-map) logs every request, HTTP code and result count.
 * Status: source + syntax check only; not compiled, not run on a device.
 */
/** Mark My Location (resting-sheet footer, iOS sim 2026-12-05): a spot with no Google place ID. Its id is
 * "marked:<lat>,<lon>"; Directions / ETA / navigation route to its coordinates and the place card skips the Google +
 * Apple lookups for it (all checks go through this helper). */
internal fun isMarkedId(id: String?): Boolean = id?.startsWith("marked:") == true
/** A plain street address from Apple search ("address:lat,lon"): a real result with a point but no business record. */
internal fun isAddressId(id: String?): Boolean = id?.startsWith(AppleSearch.ADDRESS_PREFIX) == true
/** Places known only by their point (marked spot or street address): no Google/Apple record to look up. */
internal fun isCoordinateId(id: String?): Boolean = isMarkedId(id) || isAddressId(id)
/** The point inside a "marked:lat,lon" / "address:lat,lon" id, or null when the id is another kind or damaged. */
internal fun coordinatesOf(id: String?): Pair<Double, Double>? {
    if (!isCoordinateId(id)) return null
    val p = id!!.substringAfter(':').split(',').mapNotNull { it.toDoubleOrNull() }
    return if (p.size == 2 && p[0] in -90.0..90.0 && p[1] in -180.0..180.0) p[0] to p[1] else null
}

/** poiType = iOS POI type from Apple's place data (styleAttributes key 6, AppleSearch); picks the iOS badge in [placeGlyph].
 * Null for Google/marked/saved records, which fall back to matching the [type] text. */
data class PlaceResult(val id: String, val name: String, val address: String?, val type: String?, val lat: Double, val lon: Double, val poiType: Int? = null,
                       /** Apple's map area to show for it; null = not known (saved places, dropped pins). */ val area: AppleSearch.Region? = null)

/** mainMatches = character ranges of [main] that match what was typed (Places autocomplete "matches"; iOS shows them bold). */
data class PlaceSuggestion(val placeId: String?, val main: String, val secondary: String?, val full: String, val mainMatches: List<IntRange> = emptyList())

object PlaceSearch {
    private const val BASE = "https://places.googleapis.com/v1"
    private const val FIELDS = "id,displayName,formattedAddress,location,primaryTypeDisplayName"
    // Place card (IosChrome.PlaceBody); contract read with curl 2026-11-29 (Charminar sample).
    private const val FALLBACK_FIELDS = "displayName,primaryTypeDisplayName,formattedAddress,shortFormattedAddress,editorialSummary,regularOpeningHours.weekdayDescriptions,nationalPhoneNumber,websiteUri,reviews"
    private const val DETAIL_FIELDS = "nationalPhoneNumber,websiteUri,currentOpeningHours.openNow,regularOpeningHours.openNow,rating,userRatingCount,photos.name"
    private val main = Handler(Looper.getMainLooper())
    private var apiKey: String = ""
    // Bumped by every new request so a slow, older reply can't overwrite a newer one.
    @Volatile private var generation = 0
    // Query of the last explicit search: the 300 ms typing debounce must not replace its results.
    private var lastSearchQuery: String? = null

    val suggestions = mutableStateListOf<PlaceSuggestion>()
    val results = mutableStateListOf<PlaceResult>()
    var selectedId by mutableStateOf<String?>(null)
        private set
    var status by mutableStateOf<String?>(null)
        private set

    /** Map centre for locationBias; set by MainActivity. Null → no bias. */
    var biasProvider: () -> Pair<Double, Double>? = { null }
    /** Visible map area [south, west, north, east] for "Search this area" (user 2026-12-05); set by MainActivity. */
    var areaProvider: () -> DoubleArray? = { null }
    /** MainActivity draws pins / moves the camera / clears pins. */
    // flyCamera=false when the caller selects the place right after (pickSuggestion): select() flies once; two
    // back-to-back animateCamera calls cancel each other (log 2026-12-04: "camera fly result" + "camera fly select" 4 ms apart).
    var onResultsShown: (places: List<PlaceResult>, flyCamera: Boolean) -> Unit = { _, _ -> }
    /** Search results list arrived (keyboard Search / Recents / Find Nearby) — MainScreen lowers the sheet (LiveTune.searchResultsDetent). */
    var onResultsListed: () -> Unit = {}
    /** Place X went back to the results (user 2026-12-05 "search minimize but return"): MainScreen lowers the sheet. */
    var onBackToResults: () -> Unit = {}
    /** Lowers the open place card to its title bar, the place stays selected (set by MainScreen); called for a tap on the empty map. */
    var minimizeCard: () -> Unit = {}
    var onPlaceSelected: (PlaceResult) -> Unit = {}
    /** The area Apple wants shown for the results just listed; null = fit the pins. */
    internal var resultsArea: AppleSearch.Region? = null
        private set
    /** Id of a place tapped on the map itself: it is in sight already, so the map keeps its zoom (OURS). */
    internal var tappedOnMap: String? = null
    /** Selected place-card X/Back tells the map to fade only this place's added pin. */
    var onPlaceDeselected: (String) -> Unit = {}
    var onCleared: () -> Unit = {}
    /** Place card Distance cell: user's last-known (lat, lon); MainActivity supplies it. */
    var userProvider: () -> Pair<Double, Double>? = { null }

    /** The selected result, or null (place card shows while non-null). */
    val selectedPlace: PlaceResult? get() = selectedId?.let { id -> results.firstOrNull { it.id == id } }

    /** Purpose: retain one marked coordinate independently of search/card visibility, using this existing owner.
     * Invocation: footer, map long-press, saved mark reopening and Remove. Contract: main-thread state;
     * each replacement/removal invalidates older geocoder/restore replies. JSON preferences retain the current mark
     * across process restarts; Activity rebind redraws it without selecting a card.
     * Visual: one red marked pin survives card minimisation, X and a new search until Remove/replacement.
     * Verification: source/PSI review; Android UI and geocoder execution require an authorized build. */
    var markedPlace by mutableStateOf<PlaceResult?>(null); private set
    private var markGeneration = 0
    private const val MARK_PREFS = "com.iosmaps.rea.marked"
    private const val MARK_KEY = "place"
    private var markRestoreStarted = false
    internal var onMarkedChanged: () -> Unit = {}

    internal fun markedCoordinates(lat: Double, lon: Double): String =
        "%.6f, %.6f".format(java.util.Locale.US, lat, lon)

    /** Purpose/Invocation: MainActivity starts one off-main read beside its other store loads.
     * Contract: strict complete JSON record, finite coordinates and matching marked ID; bad records log and stay absent.
     * Only main publishes, and a newer user operation wins over the disk reply. Retain only application Context.
     * Visual: redraw the red pin only; never select, fly to it or open its card. Verification: source/parser, no device run. */
    fun loadMarked(context: Context) {
        if (markRestoreStarted) return
        markRestoreStarted = true
        val app = context.applicationContext
        appCtx = app
        val request = markGeneration
        Thread({
            val restored = runCatching {
                val raw = app.getSharedPreferences(MARK_PREFS, Context.MODE_PRIVATE).getString(MARK_KEY, null)
                if (raw == null) {
                    DiagLog.post("mark: restore skipped no saved location")
                    null
                } else {
                    val o = JSONObject(raw)
                    val id = o.opt("id") as? String
                    val name = o.opt("name") as? String
                    val address = o.opt("address") as? String
                    val lat = (o.opt("lat") as? Number)?.toDouble()
                    val lon = (o.opt("lon") as? Number)?.toDouble()
                    require(id != null && isMarkedId(id) && !name.isNullOrBlank() && !address.isNullOrBlank()) { "missing or invalid text fields" }
                    require(lat != null && lon != null && lat.isFinite() && lon.isFinite() && lat in -90.0..90.0 && lon in -180.0..180.0) { "missing or invalid coordinates" }
                    val coordinates = id.removePrefix("marked:").split(',')
                    require(coordinates.size == 2 && coordinates[0].toDoubleOrNull() == lat && coordinates[1].toDoubleOrNull() == lon) { "id does not match coordinates" }
                    PlaceResult(id, name, address, null, lat, lon)
                }
            }.onFailure { DiagLog.post("mark: restore skipped ${it.message ?: it.javaClass.simpleName}") }.getOrNull()
            if (restored != null) main.post {
                if (request != markGeneration || markedPlace != null) {
                    DiagLog.post("mark: restore skipped newer mark operation")
                    return@post
                }
                ++markGeneration; markedPlace = restored
                onMarkedChanged()
                DiagLog.post("mark: restored ${restored.lat},${restored.lon}")
            }
        }, "MarkedLocationRestore").start()
    }

    /** Purpose/Invocation: drop/move, address completion, saved-mark reopening and Remove persist the current mark.
     * Contract: same private JSON/apply pattern as HomeWorkPlaces/FavouritePlaces; one atomic snapshot or key removal.
     * Disk writes are asynchronous; only application Context is retained. Verification: source/parser, restart pending. */
    private fun saveMarked() {
        val app = appCtx ?: run { DiagLog.post("mark: save skipped no context"); return }
        val place = markedPlace
        runCatching {
            val editor = app.getSharedPreferences(MARK_PREFS, Context.MODE_PRIVATE).edit()
            if (place == null) editor.remove(MARK_KEY).apply()
            else editor.putString(MARK_KEY, JSONObject().put("id", place.id).put("name", place.name)
                .put("address", place.address ?: markedCoordinates(place.lat, place.lon)).put("lat", place.lat).put("lon", place.lon).toString()).apply()
            DiagLog.post(if (place == null) "mark: cleared" else "mark: saved")
        }.onFailure { DiagLog.post("mark: save failed ${it.javaClass.simpleName}") }
    }

    /** Purpose/Invocation: drop or move the marked pin immediately, then resolve its street address.
     * Contract: coordinates are authoritative; Geocoder runs off-main and only the latest generation publishes.
     * No provider/empty/error keeps coordinates visible; drop/move and resolved address each persist the record.
     * Address completion never reopens a dismissed card.
     * Visual: Marked Location card and red pin appear before the lookup; existing distance/ETA use the new ID.
     * Verification: source guards and PSI; real provider and long-press interaction not exercised. */
    fun markLocation(context: Context, lat: Double, lon: Double) {
        if (!lat.isFinite() || !lon.isFinite() || lat !in -90.0..90.0 || lon !in -180.0..180.0) {
            DiagLog.post("mark: invalid coordinates"); return
        }
        val moved = markedPlace != null
        val request = ++markGeneration
        val place = PlaceResult("marked:$lat,$lon", "Marked Location", markedCoordinates(lat, lon), null, lat, lon)
        appCtx = context.applicationContext
        markedPlace = place
        saveMarked()
        lastSearchQuery = null; MapChromeState.showSearchHere = false
        onMarkedChanged()
        DiagLog.post("mark: ${if (moved) "moved" else "dropped"} $lat,$lon")
        openPlace(place)
        val app = context.applicationContext
        Thread({
            @Suppress("DEPRECATION")
            val address = try {
                if (android.location.Geocoder.isPresent()) android.location.Geocoder(app, java.util.Locale.getDefault())
                    .getFromLocation(lat, lon, 1)?.firstOrNull()?.getAddressLine(0)?.takeIf { it.isNotBlank() }
                else null
            } catch (e: Exception) {
                DiagLog.post("mark: geocoder failed ${e.javaClass.simpleName}"); null
            }
            main.post {
                if (request != markGeneration || markedPlace?.id != place.id) return@post
                val resolved = place.copy(address = address ?: place.address)
                markedPlace = resolved
                saveMarked()
                val index = results.indexOfFirst { it.id == place.id }
                if (index >= 0) results[index] = resolved
                onMarkedChanged()
                DiagLog.post("mark: ${if (address == null) "coordinates fallback" else "address updated"}")
            }
        }, "MarkedLocation").start()
    }

    /** Purpose/Invocation: explicit Remove deletes only the current marked pin, never saved favourites.
     * Contract: displayed ID must still be current; invalidate lookup and clear preferences before redraw/selection dismissal.
     * Visual: pin disappears and its card closes; unrelated search results survive. Verification: source/PSI. */
    fun removeMarked(id: String) {
        if (markedPlace?.id != id) return
        ++markGeneration; markedPlace = null
        saveMarked()
        if (selectedId == id) deselect()
        results.removeAll { it.id == id }
        onMarkedChanged()
        DiagLog.post("mark: removed")
    }

    /** Purpose/Invocation: place-card X/Back returns to results and dismisses the selected map pin.
     * Contract: capture the old ID before clearing selection; retain result rows for reselection.
     * Visual: MainActivity forwards that ID to the existing pin fade, leaving other result pins intact.
     * Verification: source/caller and syntax checks; device X/Back/reselection testing pending. */
    /** true when the shown place was opened directly (map POI, Places tile, favourite star) rather than picked from a
     * search's results; the place X then goes back home instead of to a results list (user 2026-12-05 "X in place should
     * go back to previous, whether that be the existing search or ..."). */
    var openedDirect by mutableStateOf(false); private set

    /** Opens a place we know from Apple's lists without its kind (suggestions): its kind and with it the picture of its pin come from Apple first. */
    fun openKnown(place: PlaceResult) {
        val muid = AppleSearch.muidOf(place.id)
        if (muid == null || place.poiType != null) return openPlace(place)
        val gen = ++generation
        Thread {
            val kind = AppleSearch.lookup(muid)?.poiType
            DiagLog.post("place kind by id found=${kind != null}")
            main.post { if (gen == generation) openPlace(place.copy(poiType = kind)) }
        }.start()
    }

    /** Open a known place without a search (Places tile, favourite star): same steps openPlaceId runs after its fetch,
     * so the in-sheet card (selectedPlace = a member of results) can show it. */
    fun openPlace(place: PlaceResult) {
        DiagLog.post("places open direct")
        // Purpose/Contract: a saved coordinate record becomes and persists the current mark; the same ID keeps its resolved address.
        // Invocation: favourite tile/star, marked pin and openPlaceId. Verification: source/PSI; persistence UI pending.
        if (isMarkedId(place.id) && markedPlace?.id != place.id) {
            ++markGeneration; markedPlace = place; saveMarked(); onMarkedChanged()
            DiagLog.post("mark: restored ${place.lat},${place.lon}")
        }
        generation++
        suggestions.clear(); results.clear(); status = null
        val opened = markedPlace?.takeIf { isMarkedId(place.id) && it.id == place.id } ?: place
        results.add(opened); onResultsShown(listOf(opened), false); select(opened)
        openedDirect = true
    }

    fun deselect() {
        val id = selectedId ?: return
        DiagLog.post("places deselect")
        selectedId = null
        onPlaceDeselected(id)
    }

    /** Blocking (worker thread): phone, website, open-now, rating, photo names for one place. */
    fun fetchDetails(id: String): JSONObject? = get("places/$id", DETAIL_FIELDS)

    /** Blocking (worker thread): Google place id for a place known only by name + coordinates (airport list rows, Apple data).
     * Same searchText request as [search] with a tight circle bias; accepted only within [maxMeters] of the coordinates. */
    fun resolveGoogleId(name: String, lat: Double, lon: Double, maxMeters: Float = 150f): String? {
        val body = JSONObject().put("textQuery", name).put("pageSize", 3).put("locationBias", JSONObject().put("circle",
            JSONObject().put("center", JSONObject().put("latitude", lat).put("longitude", lon)).put("radius", maxMeters.toDouble())))
        val json = post("places:searchText", body, "places.id,places.location")
        val arr = json?.optJSONArray("places")
        val best = (0 until (arr?.length() ?: 0)).mapNotNull { arr?.optJSONObject(it) }.mapNotNull { o ->
            val loc = o.optJSONObject("location") ?: return@mapNotNull null
            val d = FloatArray(1); android.location.Location.distanceBetween(lat, lon, loc.optDouble("latitude"), loc.optDouble("longitude"), d)
            (o.optString("id").takeIf { it.isNotEmpty() } ?: return@mapNotNull null) to d[0]
        }.filter { it.second <= maxMeters }.minByOrNull { it.second }
        DiagLog.post("places resolve '$name' ok=${json != null} n=${arr?.length() ?: 0} match=${best != null} dist=${best?.second?.toInt()}")
        return best?.first
    }

    /** Blocking (worker thread): Google data for the place-card sections when the iOS lookup finds no match
     *  (user 2026-12-03 "fall back to Google"). Separate mask so the normal details call stays cheap.
     *  Contract read from a live Places API (New) sample 2026-12-03: editorialSummary.text, regularOpeningHours.
     *  weekdayDescriptions ("Monday: 8:00 AM – 12:00 AM"), formattedAddress, reviews[].text.text; any may be absent. */
    fun fetchFallback(id: String): JSONObject? = get("places/$id", FALLBACK_FIELDS)

    /** Blocking (worker thread): one photo as JPEG bytes (media endpoint redirects once to the image). */
    fun photoBytes(name: String): ByteArray? {
        if (name.startsWith("https://")) return applePhoto(name)
        if (apiKey.isEmpty()) return null
        return try {
            val c = URL("$BASE/$name/media?maxHeightPx=400&key=$apiKey").openConnection() as HttpURLConnection
            c.connectTimeout = 10_000; c.readTimeout = 15_000
            try {
                if (c.responseCode != 200) { DiagLog.post("place photo http ${c.responseCode}"); null } else c.inputStream.use { it.readBytes() }
            } finally { c.disconnect() }
        } catch (e: Exception) { DiagLog.post("place photo failed: ${e.javaClass.simpleName} ${e.message}"); null }
    }

    /** Blocking: one photo of Apple's answer. Apple's image host serves any size asked for in the name; 800 px also does for the viewer. */
    private fun applePhoto(url: String): ByteArray? = try {
        val c = URL(url.replace("/1200x1200bb", "/800x800bb")).openConnection() as HttpURLConnection
        c.connectTimeout = 10_000; c.readTimeout = 15_000
        try {
            if (c.responseCode != 200) { DiagLog.post("place photo http ${c.responseCode} ${c.url.host}"); null } else c.inputStream.use { it.readBytes() }
        } finally { c.disconnect() }
    } catch (e: Exception) { DiagLog.post("place photo failed: ${e.javaClass.simpleName} ${e.message}"); null }

    /** false in this app: it ships without a Google key, everything comes from Apple. */
    val hasGoogleKey: Boolean get() = apiKey.isNotEmpty()

    private var appCtx: Context? = null // for RecentSearches (remember latest search, user 2026-11-29)

    /** Same Google key, used by Directions (Routes API computeRoutes). */
    fun apiKeyForRoutes(): String = apiKey

    fun init(context: Context) {
        appCtx = context.applicationContext
        apiKey = try {
            context.packageManager.getApplicationInfo(context.packageName, PackageManager.GET_META_DATA)
                .metaData?.getString("com.google.android.geo.API_KEY").orEmpty()
        } catch (e: Exception) { "" }
        DiagLog.post("places init keyPresent=${apiKey.isNotEmpty()}")
    }

    fun autocomplete(query: String) {
        val q = query.trim()
        if (q == lastSearchQuery) return
        val gen = ++generation
        if (q.isEmpty()) { suggestions.clear(); return }
        val vp = viewport()
        Thread {
            // Apple AUTOCOMPLETE (item 11): QUERY rows run a search for their completion, BUSINESS rows open the place
            // (PLACE_LOOKUP by muid), ADDRESS rows search "line, extra" (their centre is only approximate, APPLE_SEARCH_SPEC).
            val entries = AppleSearch.autocomplete(q, vp)
            val list = suggestionsOf(entries)
            DiagLog.post("places autocomplete apple n=${list.size} of ${entries?.size} ok=${entries != null}")
            main.post { if (gen == generation) { suggestions.clear(); suggestions.addAll(list) } }
        }.start()
    }

    /** Apple suggestion rows -> our rows. [queries] = false leaves out "search for ..." rows (Directions stops need a place). */
    internal fun suggestionsOf(entries: List<AppleSearch.Entry>?, queries: Boolean = true): List<PlaceSuggestion> =
            entries.orEmpty().mapNotNull { e ->
                when (e.type) {
                    AppleSearch.EntryType.BUSINESS -> e.muid?.let { PlaceSuggestion("${AppleSearch.ID_PREFIX}${it.toULong()}", e.main, e.extra, listOfNotNull(e.main, e.extra).joinToString(", "), e.mainSpans) }
                    AppleSearch.EntryType.QUERY -> if (!queries) null else PlaceSuggestion(null, e.main, e.extra, e.completion ?: e.main, e.mainSpans)
                    AppleSearch.EntryType.ADDRESS -> PlaceSuggestion(null, e.main, e.extra, listOfNotNull(e.main, e.extra).joinToString(", "), e.mainSpans)
                    AppleSearch.EntryType.OTHER -> null
                }
            }

    /** MapChrome "Search here": re-run the last search biased to where the map is now. */
    fun searchHere() { lastSearchQuery?.let { search(it, here = true) } }

    /** around: the area a link names; null = the map on screen. */
    internal fun search(query: String, here: Boolean = false, around: AppleSearch.Region? = null) {
        if (!here) appCtx?.let { RecentSearches.add(it, query) }
        val q = query.trim(); val gen = ++generation
        if (q.isEmpty()) return
        lastSearchQuery = q
        MapChromeState.showSearchHere = false
        status = "Searching…"; selectedId = null; openedDirect = false
        // Apple SEARCH (item 11) with the visible map as the viewport, like iOS. here = "Search this area": results outside
        // the visible rectangle are dropped (the old Google path restricted to it the same way).
        val area = if (here) areaProvider() else null
        val vp = around ?: viewport()
        Thread {
            val reply = AppleSearch.search(q, vp)
            val all = reply?.places.orEmpty()
            val list = if (area == null) all else all.filter { com.iosmaps.core.SmallIssues.contains(area[0], area[1], area[2], area[3], it.lat, it.lon) }
            val json = reply
            DiagLog.post("places search apple n=${list.size} of ${all.size} ok=${reply != null} here=$here area=${area != null} region=${reply?.region != null}")
            main.post {
                if (gen != generation) return@post
                suggestions.clear(); results.clear(); results.addAll(list)
                status = when { json == null -> "Search failed"; list.isEmpty() && here -> ChromeStrings.searchHereEmpty; list.isEmpty() -> "No Results"; else -> null }
                resultsArea = reply?.region; onResultsShown(list, !here); resultsArea = null
                if (list.isNotEmpty() && !here) onResultsListed()
            }
        }.start()
    }

    fun pickSuggestion(s: PlaceSuggestion) {
        DiagLog.post("places pick suggestion hasId=${s.placeId != null}")
        val id = s.placeId ?: return search(s.full)
        openPlaceId(id)
    }

    /**
     * Open a place card from a place ID — engine-neutral entry point. Today the Google map's POI tap calls it
     * (MainActivity); a future in-house map engine only has to hand over the tapped place's ID (user 2026-11-29).
     */
    fun openPlaceId(id: String) {
        DiagLog.post("places open id")
        // Purpose/Invocation: marked favourites/recents reopen by coordinates, never through Google Places IDs.
        // Contract: prefer the complete saved record; validate legacy coordinate IDs before constructing a fallback.
        // Visual: the same Marked Location card/pin. Verification: source/PSI; saved-record UI pending.
        if (isMarkedId(id)) {
            val saved = markedPlace?.takeIf { it.id == id } ?: FavouritePlaces.items.firstOrNull { it.id == id }
            val coordinates = id.removePrefix("marked:").split(',')
            val lat = coordinates.getOrNull(0)?.toDoubleOrNull()
            val lon = coordinates.getOrNull(1)?.toDoubleOrNull()
            val place = saved ?: if (coordinates.size == 2 && lat != null && lon != null && lat.isFinite() && lon.isFinite() &&
                lat in -90.0..90.0 && lon in -180.0..180.0) PlaceResult(id, "Marked Location", markedCoordinates(lat, lon), null, lat, lon) else null
            if (place != null) openPlace(place) else { status = "Marked location isn't available"; DiagLog.post("mark: invalid saved location") }
            return
        }
        // A street address reopened from Recents or a saved list: its id holds the point, the row's label is the address.
        if (isAddressId(id)) {
            val at = coordinatesOf(id) ?: run { DiagLog.post("places bad address id"); status = "Search failed"; return }
            openPlace(FavouritePlaces.items.firstOrNull { it.id == id }
                ?: PlaceResult(id, RecentSearches.items.firstOrNull { it.placeId == id }?.label ?: "Address", null, null, at.first, at.second))
            return
        }
        val gen = ++generation
        status = "Searching…"
        val muid = AppleSearch.muidOf(id)
        Thread {
            // Apple ids (search results, suggestions, places saved from them) -> PLACE_LOOKUP; older saved Google ids keep the Google lookup.
            val place = if (muid != null) AppleSearch.lookup(muid) else parsePlace(get("places/$id", FIELDS))
            main.post {
                if (gen != generation) return@post
                suggestions.clear(); results.clear()
                DiagLog.post("places details ok=${place != null}")
                if (place == null) { status = "Search failed"; return@post }
                status = null; results.add(place); onResultsShown(listOf(place), false); select(place); openedDirect = true
            }
        }.start()
    }

    /** The place of an Apple Maps link: by Apple's number, else its point (named, or a dropped pin), else the address. */
    internal fun openLinked(context: Context, spot: MapLinks.Spot, name: String?) {
        val gen = ++generation; val p = spot.point
        fun atPoint(p: MapLinks.Point) {
            val title = name ?: spot.text
            if (title == null) markLocation(context, p.lat, p.lon)
            else openPlace(PlaceResult("${AppleSearch.ADDRESS_PREFIX}${p.lat},${p.lon}", title, spot.text, null, p.lat, p.lon))
        }
        if (spot.muid == null && p != null) return atPoint(p)
        status = "Searching…"
        Thread {
            val place = spot.muid?.let { AppleSearch.lookup(it) }
                ?: spot.text?.takeIf { p == null }?.let { AppleSearch.search(it, null, 5)?.places?.firstOrNull() }?.let { if (name != null) it.copy(name = name) else it }
            main.post {
                if (gen != generation) return@post
                DiagLog.post("map link place byId=${spot.muid != null} found=${place != null} point=${p != null}")
                if (place != null) openPlace(place) else if (p != null) atPoint(p)
                else { suggestions.clear(); results.clear(); status = "No Results"; onResultsListed() }
            }
        }.start()
    }

    /** A tap on the map's own icon, station or name. `muid` 0 = only the name is known: the nearest place Apple finds for that name
     * within 250 m. Nothing found = a card with the name at that point, so a tap never does nothing. */
    fun openFromMap(muid: Long, name: String, lat: Double, lon: Double) {
        DiagLog.post("map place tap byId=${muid != 0L} named=${name.isNotBlank()}")
        val gen = ++generation
        Thread {
            val place = placeAt(muid, name, lat, lon)
            main.post { if (gen == generation && place != null) { tappedOnMap = place.id; openPlace(place) } }
        }.start()
    }
    /** The place behind [openFromMap]'s tap; blocking, null = nothing there. Also used during a trip (NavStops). */
    internal fun placeAt(muid: Long, name: String, lat: Double, lon: Double): PlaceResult? {
            // The pin takes the icon's own spot: Apple's address point of the same place can lie metres away (owner 2026-12-24 "Pin posit of").
            val byId = if (muid != 0L) AppleSearch.lookup(muid)?.copy(lat = lat, lon = lon) else null
            val d = FloatArray(1)
            fun metres(p: PlaceResult): Float { android.location.Location.distanceBetween(lat, lon, p.lat, p.lon, d); return d[0] }
            val byName = if (byId == null && name.isNotBlank())
                AppleSearch.search(name, AppleSearch.Region(lat - 0.004, lon - 0.005, lat + 0.004, lon + 0.005), 10)?.places?.minByOrNull { metres(it) }?.takeIf { metres(it) <= 250f } else null
            val place = byId ?: byName ?: name.takeIf { it.isNotBlank() }?.let { PlaceResult("${AppleSearch.ADDRESS_PREFIX}$lat,$lon", it.replace('\n', ' '), null, null, lat, lon) }
            DiagLog.post("map place tap result=${if (byId != null) "id" else if (byName != null) "name" else if (place != null) "point" else "none"}")
            return place
    }

    /** Purpose: select a real place and record its exact ID in history, preserving same-name places.
     * Invocation: results, map POI and saved-place reopening. Contract: invalidate outstanding search/details replies,
     * consume any Places row Home/Work/Add choice once, then retain existing selection/prefetch callbacks.
     * Verification: source/caller review; Android persistence and UI acceptance pending. */
    fun select(place: PlaceResult) {
        DiagLog.post("places select")
        generation++ // a reply started before the user's pick cannot replace the selected card
        if (HomeWorkPlaces.capture(place)) return // Set up Home/Work sheet shows its Details step; no card, no camera
        selectedId = place.id
        appCtx?.let { RecentSearches.addPlace(it, place) }
        HomeWorkPlaces.onSelected(appCtx, place) // armed Home/Work/Add choice from the Places row
        LookAroundState.prefetch(place.lat, place.lon) // Look Around pre-download (user 2026-11-30)
        onPlaceSelected(place)
    }

    // categoryPins — an airport category list (Terminals, Restrooms...) behaves like a search on iOS: its places become the
    // result dots on the map and the camera fits them (user 2026-12-08). The previous results come back when the list
    // closes, unless a row was opened meanwhile (then the opened place owns the results).
    private var categorySaved: List<PlaceResult>? = null
    private var categoryIds: List<String> = emptyList()
    fun showCategoryPins(list: List<PlaceResult>) {
        if (categorySaved == null) categorySaved = results.toList()
        generation++ // an in-flight search reply must not replace the category dots
        // Keep the selected place (the airport) in results: the place card only shows while selectedPlace (= the
        // selected id found in results) exists, and the category sheet lives inside that card. Dropping it closed the
        // card + sheet and restoring it reopened the card in a loop (user 2026-12-08 "place sheet kept forcing open").
        val keep = selectedPlace
        val all = if (keep != null && list.none { it.id == keep.id }) listOf(keep) + list else list
        categoryIds = all.map { it.id }
        results.clear(); results.addAll(all)
        DiagLog.post("airport category pins n=${list.size}")
        onResultsShown(all, true)
    }
    fun clearCategoryPins() {
        val prev = categorySaved ?: return
        categorySaved = null
        if (results.map { it.id } != categoryIds) { DiagLog.post("airport category pins kept (place opened)"); return }
        // a grey dot from this list was tapped (selected, results unchanged): keep the dots like iOS search results,
        // restoring the old results here would drop the selected dot and close its card
        if (selectedId != null && selectedId != categoryIds.firstOrNull() && selectedId in categoryIds) {
            DiagLog.post("airport category pins kept (dot opened)"); return
        }
        results.clear(); results.addAll(prev)
        DiagLog.post("airport category pins cleared restore=${prev.size}")
        onResultsShown(prev, false)
    }

    /** The text changed: no answer to the old one may arrive any more. Nothing on screen changes. */
    fun dropPending() { generation++; lastSearchQuery = null }
    fun clear() {
        generation++; lastSearchQuery = null; MapChromeState.showSearchHere = false
        suggestions.clear(); results.clear(); selectedId = null; status = null
        onCleared()
    }

    /** Apple viewport: the visible map area, else ±0.05° around the map centre, else none. */
    internal fun viewport(): AppleSearch.Region? = areaProvider()?.takeIf { it.size >= 4 }?.let { AppleSearch.Region(it[0], it[1], it[2], it[3]) }
        ?: biasProvider()?.let { (lat, lon) -> AppleSearch.Region(lat - 0.05, lon - 0.05, lat + 0.05, lon + 0.05) }

    private fun parsePlace(o: JSONObject?): PlaceResult? {
        o ?: return null
        val loc = o.optJSONObject("location") ?: return null
        if (!loc.has("latitude") || !loc.has("longitude")) return null
        return PlaceResult(
            id = o.optString("id"),
            name = o.optJSONObject("displayName")?.optString("text")?.takeIf { it.isNotEmpty() } ?: o.optString("formattedAddress"),
            address = o.optString("formattedAddress").takeIf { it.isNotEmpty() },
            type = o.optJSONObject("primaryTypeDisplayName")?.optString("text")?.takeIf { it.isNotEmpty() },
            lat = loc.getDouble("latitude"), lon = loc.getDouble("longitude"),
        )
    }

    /** Blocking (worker thread): places:searchNearby for Suggested Places (SuggestedPlaces.kt; contract curl-read 2026-12-05). */
    internal fun searchNearby(body: JSONObject, fieldMask: String): JSONObject? = post("places:searchNearby", body, fieldMask)

    private fun post(path: String, body: JSONObject, fieldMask: String?): JSONObject? = request("POST", path, body, fieldMask)
    private fun get(path: String, fieldMask: String): JSONObject? = request("GET", path, null, fieldMask)

    /** Blocking HTTP; called on worker threads only. Returns null on any failure (logged). */
    private fun request(method: String, path: String, body: JSONObject?, fieldMask: String?): JSONObject? {
        if (apiKey.isEmpty()) { DiagLog.post("places $path skipped: no API key"); return null }
        return try {
            val c = URL("$BASE/$path").openConnection() as HttpURLConnection
            c.requestMethod = method; c.connectTimeout = 10_000; c.readTimeout = 10_000
            c.setRequestProperty("X-Goog-Api-Key", apiKey)
            fieldMask?.let { c.setRequestProperty("X-Goog-FieldMask", it) }
            if (body != null) {
                c.doOutput = true
                c.setRequestProperty("Content-Type", "application/json")
                c.outputStream.use { it.write(body.toString().toByteArray()) }
            }
            try {
                val code = c.responseCode
                if (code != 200) {
                    val err = c.errorStream?.bufferedReader()?.use { it.readText() }.orEmpty()
                    DiagLog.post("places $path http $code ${err.replace(Regex("\\s+"), " ").take(800)}"); null
                } else JSONObject(c.inputStream.bufferedReader().use { it.readText() })
            } finally { c.disconnect() }
        } catch (e: Exception) {
            DiagLog.post("places $path failed: ${e.javaClass.simpleName} ${e.message}"); null
        }
    }
}

/**
 * searchResultsList — shown in the card body whenever the search field has text:
 * suggestion rows while typing (magnifier + name + grey address), result rows after a search
 * (pin + name + grey "type · address"), the selected result tinted blue-grey, or a grey status line
 * ("Searching…", "No Results", "Search failed"). Row geometry reuses ExtrasProvisional (not REA-traced).
 * Appearance contract: names/icons read MapsAppearance at composition time for the profile Day/Night/Auto choice.
 * Verification: Kotlin syntax/source review; runtime colors and selection pending an authorized build.
 */
/** One search/suggestion row; key travels with the row so count and keys always come from the same snapshot. */
private data class SearchRow(val icon: Int, val text: Pair<String, String?>, val onTap: () -> Unit, val key: String)

@Composable
internal fun SearchResultsList(state: androidx.compose.foundation.lazy.LazyListState = androidx.compose.foundation.lazy.rememberLazyListState()) {
        // Codex lag item 4: derive the row presentation when the result/suggestion lists change, not on every
        // recomposition (selection changes recompose this list). The lists are mutableStateListOf mutated in place,
        // so derivedStateOf (reads contents) is used instead of remember keyed by list identity.
        // Crash fix 2026-12-06 (phone CRASH-PREV: IndexOutOfBounds in the key lambda, PlaceSearch.kt:537): the lazy list
        // read rows.size from this derived state but keys from a separate list captured at composition, so after the
        // lists changed the two disagreed (1 row, 0 keys). Each row now carries its own key from the same snapshot.
        val rows by remember { derivedStateOf<List<SearchRow>> { if (PlaceSearch.results.isNotEmpty()) {
            PlaceSearch.results.map { p ->
                SearchRow(placeGlyph(p.type, p.poiType), p.name to listOfNotNull(p.type, p.address).joinToString(" · ").ifEmpty { null }, { PlaceSearch.select(p) }, "place:${p.id}")
            }
        } else {
            PlaceSearch.suggestions.mapIndexed { i, s -> SearchRow(R.drawable.sf_magnifyingglass, s.main to s.secondary, { PlaceSearch.pickSuggestion(s) }, "suggestion:${s.placeId ?: s.full}:$i") }
        } } }
        val selectedIndex = PlaceSearch.results.indexOfFirst { it.id == PlaceSearch.selectedId }
        // Purpose/Invocation: results/suggestions occupy one bounded viewport rather than an eager scrolling Column.
        // Contract: place IDs retain lazy rows; each item owns its existing separator and only the outside group corners.
        // Visual: same rounded group, badges, highlighted row and spacing. Verification: PSI/source; phone layout cost pending.
        androidx.compose.foundation.lazy.LazyColumn(state = state,
            modifier = Modifier.fillMaxWidth().padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp).perfLayout("search results"),
            contentPadding = androidx.compose.foundation.layout.PaddingValues(bottom = if (rows.isEmpty()) 0.dp else 16.dp),
        ) {
            PlaceSearch.status?.let { status -> item(key = "status", contentType = "status") {
                BasicText(status, Modifier.padding(start = 4.dp, top = 8.dp, bottom = 12.dp),
                    style = TextStyle(fontFamily = MapsTypography.family, color = Verified_secondaryGray, fontSize = 15.sp))
            } }
            items(rows.size, key = { rows[it].key }, contentType = { "searchRow" }) { i ->
                val (icon, text, onTap) = rows[i]
                val top = if (i == 0) ExtrasProvisional.groupCorner else 0.dp
                val bottom = if (i == rows.lastIndex) ExtrasProvisional.groupCorner else 0.dp
                Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(topStart = top, topEnd = top, bottomStart = bottom, bottomEnd = bottom)).background(ExtrasProvisional.groupColor)) {
                Row(
                    Modifier.fillMaxWidth().heightIn(min = ExtrasProvisional.rowHeight + 8.dp)
                        .background(if (i == selectedIndex) Color(0x1F0088FF) else Color.Transparent)
                        .clickable { DiagLog.post("search row tap index=$i"); onTap() }
                        .padding(horizontal = 12.dp, vertical = 6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    // iOS 26 search rows (user screenshot 2026-12-04): glyph inside a 30dp round badge — grey for queries, blue for places.
                    // Size from the user's iOS close-up (2026-12-04): badge ≈ 0.47 × row pitch -> 25dp at our row height (was 30, "too big").
                    // Place rows: the iOS badge itself (own colour/ring/shadow), scaled so a 19 pt circle = searchBadgeDp.
                    if (LiveTune.iosSearchLook && icon != R.drawable.sf_magnifyingglass) Box(Modifier.size(LiveTune.searchBadgeDp.dp), contentAlignment = Alignment.Center) {
                        val badge = painterResource(icon)
                        val k = LiveTune.searchBadgeDp / IOS_POI_CIRCLE_PT / IOS_POI_PX_PER_PT
                        Image(badge, contentDescription = null, modifier = Modifier.requiredSize((badge.intrinsicSize.width * k).dp, (badge.intrinsicSize.height * k).dp))
                    } else if (LiveTune.iosSearchLook) Box(Modifier.size(LiveTune.searchBadgeDp.dp).clip(CircleShape)
                        .background(if (icon != R.drawable.sf_magnifyingglass) Color(0xFFFF9500) else Color(0xFF8E8E93)), contentAlignment = Alignment.Center) {
                        Image(painterResource(icon), contentDescription = null, modifier = Modifier.height((LiveTune.searchBadgeDp * 0.47f).dp), colorFilter = ColorFilter.tint(Color.White))
                    } else Box(Modifier.width(28.dp), contentAlignment = Alignment.Center) {
                        Image(painterResource(icon), contentDescription = null, modifier = Modifier.height(ExtrasProvisional.rowSymbol), colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)))
                    }
                    Spacer(Modifier.width(12.dp))
                    Column(Modifier.weight(1f)) {
                        // iOS typed suggestions (sim 2026-12-05 "cof"): the typed letters are BOLD, the rest regular.
                        // Suggestion rows only (results list is empty then); LiveTune.boldSuggestionMatches=false = old look.
                        val matches = if (LiveTune.boldSuggestionMatches && PlaceSearch.results.isEmpty()) PlaceSearch.suggestions.getOrNull(i)?.mainMatches.orEmpty() else emptyList()
                        if (matches.isNotEmpty()) BasicText(androidx.compose.ui.text.buildAnnotatedString {
                            append(text.first)
                            matches.forEach { r -> addStyle(androidx.compose.ui.text.SpanStyle(fontWeight = FontWeight.Bold), r.first, minOf(r.last + 1, text.first.length)) }
                        }, maxLines = 1, overflow = TextOverflow.Ellipsis,
                            style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = ExtrasProvisional.rowTextSize, fontWeight = FontWeight.Normal))
                        else BasicText(text.first, maxLines = 1, overflow = TextOverflow.Ellipsis,
                            style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = ExtrasProvisional.rowTextSize, fontWeight = FontWeight.Medium))
                        text.second?.let {
                            BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                style = TextStyle(fontFamily = MapsTypography.family, color = Verified_secondaryGray, fontSize = 13.sp))
                        }
                    }
                }
                if (i < rows.lastIndex) Box(Modifier.fillMaxWidth().padding(start = 52.dp).height(0.5.dp).background(ExtrasProvisional.dividerColor))
                }
            }
        }
}

/** systemGray, mirrored from MainScreen's file-private Verified (H05). */
internal val Verified_secondaryGray = Color(0xFF8E8E93)

/**
 * placeGlyph — iOS POI badge for a place result (map marker + list row). The badges are VectorKit's own artwork, style 11
 * light (gradient fill, white ring, shadow), cut from the decoded Default_Icons-30752 atlas (iosmaps-native-test 195b761,
 * raster_scale 2, so a badge PNG is 2 px per iOS point). iOS picks the badge from mapItem._styleAttributes; we only have the
 * Places API primaryTypeDisplayName, so the text is mapped to the iOS POI type whose badge shows that category (types chosen by
 * looking at the decoded badges: 24 train, 188 metro, 185 tram, 127 bus, 112 fuel, 20 food, 8 cafe, 11 hotel, 19 parking,
 * -1 iOS generic). Order matters: "Gas station"/"Bus station" must not fall into rail.
 */
internal fun placeGlyph(type: String?, poiType: Int? = null): Int {
    // Apple results carry the iOS POI type itself (styleAttributes key 6 = the badge number, AppleSearch): use iOS's own
    // pick when we have that badge; other types fall through to the category-name match below.
    poiType?.let { PoiTypeBadge[it] }?.let { return it }
    val t = type?.lowercase() ?: return R.drawable.ios_poi_generic
    return when {
        GlyphFuel.any { it in t } -> R.drawable.ios_poi_fuel
        GlyphMetro.any { it in t } -> R.drawable.ios_poi_metro
        GlyphTram.any { it in t } -> R.drawable.ios_poi_tram
        "bus" in t -> R.drawable.ios_poi_bus
        "airport" in t -> R.drawable.ios_poi_airport
        GlyphRail.any { it in t } -> R.drawable.ios_poi_rail
        "parking" in t -> R.drawable.ios_poi_parking
        else -> glyphMatch(GlyphCategories, t) ?: when {
            GlyphHotel.any { it in t } -> R.drawable.ios_poi_hotel
            GlyphCafe.any { it in t } -> R.drawable.ios_poi_cafe
            GlyphFood.any { it in t } -> R.drawable.ios_poi_restaurant
            else -> glyphMatch(GlyphBroad, t) ?: R.drawable.ios_poi_generic
        }
    }
}

/** iOS POI type -> our crop of that type's badge (91 types). Generated by tmp/badgematch-scripts/table.py: every type in the
 * iosmaps-native-test 195b761 iOS atlas whose badge art is pixel-identical to one of our ios_poi_*.png files (many iOS types
 * share one picture, e.g. 20/526/527/528 restaurant). Types with art we have no file for fall back to the name match. */
private val PoiTypeBadge = mapOf(
    6 to R.drawable.ios_poi_airport, 7 to R.drawable.ios_poi_amusement, 8 to R.drawable.ios_poi_cafe,
    9 to R.drawable.ios_poi_golf, 10 to R.drawable.ios_poi_hospital, 11 to R.drawable.ios_poi_hotel,
    13 to R.drawable.ios_poi_library, 15 to R.drawable.ios_poi_cinema, 16 to R.drawable.ios_poi_museum,
    17 to R.drawable.ios_poi_bar, 18 to R.drawable.ios_poi_park, 19 to R.drawable.ios_poi_parking,
    20 to R.drawable.ios_poi_restaurant, 22 to R.drawable.ios_poi_store, 23 to R.drawable.ios_poi_theater,
    24 to R.drawable.ios_poi_rail, 25 to R.drawable.ios_poi_university, 103 to R.drawable.ios_poi_hardware,
    104 to R.drawable.ios_poi_pub, 105 to R.drawable.ios_poi_casino, 108 to R.drawable.ios_poi_cityhall,
    110 to R.drawable.ios_poi_courthouse, 111 to R.drawable.ios_poi_firestation, 112 to R.drawable.ios_poi_fuel,
    113 to R.drawable.ios_poi_cityhall, 114 to R.drawable.ios_poi_clinic, 115 to R.drawable.ios_poi_landmark,
    116 to R.drawable.ios_poi_marina, 118 to R.drawable.ios_poi_music, 119 to R.drawable.ios_poi_vet,
    120 to R.drawable.ios_poi_pharmacy, 121 to R.drawable.ios_poi_stadium, 122 to R.drawable.ios_poi_police,
    123 to R.drawable.ios_poi_postoffice, 127 to R.drawable.ios_poi_bus, 128 to R.drawable.ios_poi_winery,
    129 to R.drawable.ios_poi_zoo, 132 to R.drawable.ios_poi_aquarium, 134 to R.drawable.ios_poi_beach,
    135 to R.drawable.ios_poi_bowling, 136 to R.drawable.ios_poi_campground, 139 to R.drawable.ios_poi_dentist,
    142 to R.drawable.ios_poi_forest, 145 to R.drawable.ios_poi_gym, 146 to R.drawable.ios_poi_forest,
    153 to R.drawable.ios_poi_forest, 159 to R.drawable.ios_poi_grocery, 169 to R.drawable.ios_poi_university,
    171 to R.drawable.ios_poi_store, 185 to R.drawable.ios_poi_tram, 188 to R.drawable.ios_poi_metro,
    198 to R.drawable.ios_poi_rail, 199 to R.drawable.ios_poi_hotspring, 213 to R.drawable.ios_poi_university,
    214 to R.drawable.ios_poi_university, 215 to R.drawable.ios_poi_university, 216 to R.drawable.ios_poi_bus,
    219 to R.drawable.ios_poi_park, 226 to R.drawable.ios_poi_atm, 230 to R.drawable.ios_poi_electronics,
    234 to R.drawable.ios_poi_store, 236 to R.drawable.ios_poi_karaoke, 243 to R.drawable.ios_poi_petstore,
    247 to R.drawable.ios_poi_tea, 285 to R.drawable.ios_poi_icecream, 286 to R.drawable.ios_poi_store,
    289 to R.drawable.ios_poi_pub, 292 to R.drawable.ios_poi_store, 296 to R.drawable.ios_poi_hotel,
    314 to R.drawable.ios_poi_pizza, 318 to R.drawable.ios_poi_nightclub, 320 to R.drawable.ios_poi_clothing,
    322 to R.drawable.ios_poi_liquor, 327 to R.drawable.ios_poi_spa, 328 to R.drawable.ios_poi_dessert,
    336 to R.drawable.ios_poi_ramen, 343 to R.drawable.ios_poi_bakery, 367 to R.drawable.ios_poi_cosmetics,
    368 to R.drawable.ios_poi_jewelry, 371 to R.drawable.ios_poi_optician, 374 to R.drawable.ios_poi_bookstore,
    379 to R.drawable.ios_poi_taxi, 380 to R.drawable.ios_poi_postoffice, 401 to R.drawable.ios_poi_church,
    402 to R.drawable.ios_poi_synagogue, 403 to R.drawable.ios_poi_hindutemple, 405 to R.drawable.ios_poi_mosque,
    464 to R.drawable.ios_poi_music, 526 to R.drawable.ios_poi_restaurant, 527 to R.drawable.ios_poi_restaurant,
    528 to R.drawable.ios_poi_restaurant,
)

/** First table entry with a whole-word hit, so "bar" never matches "barber" and "park" never "parking". */
private fun glyphMatch(table: List<Pair<List<String>, Int>>, t: String): Int? =
    table.firstOrNull { (words, _) -> words.any { w -> glyphWord(w).containsMatchIn(t) } }?.second
private fun glyphWord(w: String) = GlyphWordCache.getOrPut(w) { Regex("\\b" + Regex.escape(w) + "\\b") }
private val GlyphWordCache = java.util.concurrent.ConcurrentHashMap<String, Regex>()

/** Specific categories (user 2026-12-08 "it's a different pin depending on the thing you click"): Places
 * primaryTypeDisplayName words -> iOS POI badge (style-11 crops from iosmaps-native-test 195b761 atlas, iOS type in
 * brackets, matched by looking at the decoded badges). Checked before hotel/cafe/food so "Ramen restaurant" gets the
 * bowl and "Nightclub" the disco ball. cinema [15] is the least certain pick. */
private val GlyphCategories = listOf(
    listOf("night club", "nightclub", "disco", "dance club") to R.drawable.ios_poi_nightclub, // [318] disco ball
    listOf("ramen", "noodle", "pho", "udon") to R.drawable.ios_poi_ramen, // [336] bowl
    listOf("pizza", "pizzeria") to R.drawable.ios_poi_pizza, // [314]
    listOf("bakery", "bagel", "patisserie") to R.drawable.ios_poi_bakery, // [343]
    listOf("ice cream", "gelato", "frozen yogurt") to R.drawable.ios_poi_icecream, // [285]
    listOf("dessert", "cupcake", "donut", "candy") to R.drawable.ios_poi_dessert, // [328]
    listOf("tea house", "tea") to R.drawable.ios_poi_tea, // [247]
    listOf("brewery", "brewpub", "pub", "beer") to R.drawable.ios_poi_pub, // [104]
    listOf("winery", "wine bar", "vineyard") to R.drawable.ios_poi_winery, // [128]
    listOf("karaoke") to R.drawable.ios_poi_karaoke, // [236]
    listOf("bar", "cocktail", "lounge") to R.drawable.ios_poi_bar, // [17]
    listOf("amusement park", "theme park", "water park") to R.drawable.ios_poi_amusement, // [7]
    listOf("national park", "state park", "forest", "nature preserve", "hiking") to R.drawable.ios_poi_forest, // [142]
    listOf("campground", "camping", "rv park") to R.drawable.ios_poi_campground, // [136]
    listOf("zoo") to R.drawable.ios_poi_zoo, listOf("aquarium") to R.drawable.ios_poi_aquarium,
    listOf("hospital", "emergency room") to R.drawable.ios_poi_hospital, // [10]
    listOf("dentist", "dental") to R.drawable.ios_poi_dentist,
    listOf("veterinar", "animal hospital") to R.drawable.ios_poi_vet,
    listOf("clinic", "doctor", "medical", "urgent care", "physician") to R.drawable.ios_poi_clinic, // [114]
    listOf("pharmacy", "drugstore", "drug store", "chemist") to R.drawable.ios_poi_pharmacy, // [120]
    listOf("museum", "art gallery", "gallery") to R.drawable.ios_poi_museum, // [16]
    listOf("library") to R.drawable.ios_poi_library, listOf("book store", "bookstore", "books") to R.drawable.ios_poi_bookstore,
    listOf("university", "college") to R.drawable.ios_poi_university, // [169]
    listOf("school", "academy", "preschool", "kindergarten") to R.drawable.ios_poi_school, // [25]
    listOf("movie theater", "cinema", "movie") to R.drawable.ios_poi_cinema, // [15]
    listOf("theater", "theatre", "performing arts", "opera") to R.drawable.ios_poi_theater, // [23]
    listOf("concert", "music venue", "live music", "jazz club") to R.drawable.ios_poi_music, // [118]
    listOf("casino") to R.drawable.ios_poi_casino, listOf("bowling") to R.drawable.ios_poi_bowling,
    listOf("stadium", "arena", "ballpark") to R.drawable.ios_poi_stadium, // [121]
    listOf("gym", "fitness", "health club", "crossfit") to R.drawable.ios_poi_gym, // [145]
    listOf("golf") to R.drawable.ios_poi_golf, listOf("marina", "boat") to R.drawable.ios_poi_marina,
    listOf("beach") to R.drawable.ios_poi_beach, listOf("hot spring") to R.drawable.ios_poi_hotspring,
    listOf("spa", "massage", "yoga") to R.drawable.ios_poi_spa, // [327]
    listOf("supermarket", "grocery", "food store", "market") to R.drawable.ios_poi_grocery, // [159]
    listOf("liquor", "wine store") to R.drawable.ios_poi_liquor, listOf("pet store", "pet supply") to R.drawable.ios_poi_petstore,
    listOf("clothing", "apparel", "boutique", "shoe store") to R.drawable.ios_poi_clothing, // [320]
    listOf("jewelry", "jeweler") to R.drawable.ios_poi_jewelry, listOf("optician", "optometrist", "eyewear") to R.drawable.ios_poi_optician,
    listOf("electronics", "computer store", "cell phone store") to R.drawable.ios_poi_electronics, // [230]
    listOf("hardware", "home improvement") to R.drawable.ios_poi_hardware, // [103]
    listOf("cosmetics", "beauty supply") to R.drawable.ios_poi_cosmetics,
    listOf("police") to R.drawable.ios_poi_police, listOf("fire station") to R.drawable.ios_poi_firestation,
    listOf("post office") to R.drawable.ios_poi_postoffice, listOf("courthouse", "lawyer", "law firm") to R.drawable.ios_poi_courthouse,
    listOf("city hall", "government") to R.drawable.ios_poi_cityhall, listOf("atm") to R.drawable.ios_poi_atm,
    listOf("taxi") to R.drawable.ios_poi_taxi,
    listOf("church", "cathedral", "chapel") to R.drawable.ios_poi_church, listOf("synagogue") to R.drawable.ios_poi_synagogue,
    listOf("mosque") to R.drawable.ios_poi_mosque, listOf("hindu temple") to R.drawable.ios_poi_hindutemple,
    listOf("landmark", "tourist attraction", "monument", "historical") to R.drawable.ios_poi_landmark, // [115]
)

/** Broad words checked after hotel/cafe/food: any shop -> bag [22]; any remaining park/garden -> tree [18]. */
private val GlyphBroad = listOf(
    listOf("deli", "delicatessen", "steakhouse", "steak house", "sandwich", "burger", "hamburger", "cuisine", "bistro", "brasserie", "eatery", "buffet",
        "barbecue", "bbq", "sushi", "taco", "gastropub") to R.drawable.ios_poi_restaurant, // [20] eating places without "restaurant" in their kind
    listOf("store", "shop", "mall", "outlet", "boutique") to R.drawable.ios_poi_store,
    listOf("park", "garden", "playground", "plaza", "square") to R.drawable.ios_poi_park,
)

// Keyword lists built once (Codex lag item 4: placeGlyph rebuilt them per call, per row, per recomposition). Same order/words.
private val GlyphFuel = listOf("gas", "fuel", "petrol")
private val GlyphMetro = listOf("subway", "metro", "underground")
private val GlyphTram = listOf("tram", "light rail")
private val GlyphRail = listOf("train", "rail", "transit")
private val GlyphHotel = listOf("hotel", "motel", "lodging", "inn", "hostel")
private val GlyphCafe = listOf("cafe", "coffee")
private val GlyphFood = listOf("restaurant", "food", "bar", "bakery", "pizza", "diner", "grill")

/** iOS badge PNGs are 2 px per iOS point; a plain iOS POI badge circle is 19 pt across (style visual_points). */
internal const val IOS_POI_PX_PER_PT = 2f
internal const val IOS_POI_CIRCLE_PT = 19f
