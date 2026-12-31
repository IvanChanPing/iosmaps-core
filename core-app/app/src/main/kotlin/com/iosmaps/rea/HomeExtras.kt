package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.speech.RecognizerIntent
import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import java.net.HttpURLConnection
import java.net.URL
import java.util.Locale
import java.util.UUID
import org.json.JSONArray
import org.json.JSONObject

/**
 * HomeExtras — the pieces added on 2026-11-29 after the user compared our screen with an iOS
 * screen recording (YouTube "How to view apple map in 3D", NVG Tech; journal entry of that date):
 * search-field mic, X close button while searching, Look Around (binoculars) button, weather/AQI
 * badge, and the search-state Recents + Find Nearby lists.
 *
 * Two layouts, switched by [DevFlags.screenshotLayout] (developer flag, persisted):
 * - false (default, "REA layout"): card starts at the medium detent with Places/Recents/Guides, and
 *   the same home sections stay visible while searching.
 * - true ("screenshot layout"): card starts at the small detent (search field only, as in the
 *   recording) and, while searching, the body shows Recents + Find Nearby instead.
 * Toggle: long-press the profile button (a Toast names the active layout).
 *
 * Value sources: icons are ORIGINAL CoreGlyphs previews (attr26 weight 4, scale 3, dimension2 1 —
 * same rendition family as the existing sf_* files) copied byte-identical. Strings "Find Nearby",
 * "AQI", "Look Around" come from rea/strings_en.json. Every size/colour below is in [ExtrasProvisional]
 * — none are REA-verified yet; the screenshot only fixes WHAT is shown, not exact geometry.
 * Diagnostics: every action posts to DiagLog (imelog/iosmaps-map).
 * Status: source + syntax check only; not compiled, not rendered, not on a device.
 */

/** Developer flag. Persisted so the chosen layout survives restarts; read by MainScreen. */
object DevFlags {
    private const val PREFS = "iosmaps_dev"
    // v2 key + default true (user 2026-11-29: "It should just be the floating search bar") so an old stored false is ignored.
    private const val KEY = "screenshot_layout_v2"
    var screenshotLayout by mutableStateOf(true)
    /** Liquid-glass look (sheen + lit rim) vs plain translucent panels. Off = plain transparent (user 2026-11-30). */
    var liquidGlass by mutableStateOf(false)
        private set

    // Place card mode (user 2026-11-29): true = the search sheet itself becomes the place card (previous build,
    // default); false = a separate floating place card slides up over the bar. Long-press the binoculars to flip.
    private const val KEY_PLACE = "place_in_sheet"
    var placeInSheet by mutableStateOf(true)
        private set

    fun togglePlaceMode(context: Context) {
        placeInSheet = !placeInSheet
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_PLACE, placeInSheet).apply()
        DiagLog.post("devflag toggle placeInSheet=$placeInSheet")
        Toast.makeText(context, if (placeInSheet) "Place card: in the search sheet" else "Place card: separate card", Toast.LENGTH_SHORT).show()
    }

    fun load(context: Context) {
        placeInSheet = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_PLACE, true)
        screenshotLayout = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, true)
        LiveTune.iosSearchLook = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean("ios_search_look", true)
        DiagLog.post("devflag load screenshotLayout=$screenshotLayout iosSearchLook=${LiveTune.iosSearchLook}")
    }

    fun toggle(context: Context) {
        screenshotLayout = !screenshotLayout
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, screenshotLayout).apply()
        DiagLog.post("devflag toggle screenshotLayout=$screenshotLayout")
        Toast.makeText(context, if (screenshotLayout) "Layout: screenshot" else "Layout: REA", Toast.LENGTH_SHORT).show()
    }
}

/** NOT REA-resolved. Each value is a placeholder until traced; keep this list the fix-up queue. */
internal object ExtrasProvisional {
    val micSymbol = 17.dp                  // search field mic glyph height
    val closeButton = 44.dp                // X button takes the profile button's slot (screenshot)
    val closeSymbol = 15.dp
    val closeColor get() = ChromeGlass.circleFill     // same fill as the search field (screenshot: grey circle)
    val lookAroundButton = 48.dp           // matches Decided.controlButton
    val lookAroundSymbol = 18.dp
    val weatherCorner = 10.dp
    val weatherPadH = 8.dp
    val weatherPadV = 5.dp
    val weatherSymbol = 16.dp
    val weatherTempSize = 15.sp
    val weatherAqiSize = 11.sp
    val groupCorner = 20.dp                // grouped Recents / Find Nearby boxes
    val groupColor get() = if (MapsAppearance.night) Color(0x2E767680) else Color(0x14767680) // dark value matched by eye (user iOS dark screenshots 2026-12-04)
    val rowHeight = 44.dp
    val rowSymbol = 20.dp
    val rowTextSize = 17.sp
    val dividerColor get() = MapsAppearance.divider
    // Find Nearby chips. iOS 26.5 sim, US locale (2026-12-05, 003_A_search_focused_from_resting tree): Restaurants, Fast Food,
    // Gas Stations on screen, then Lunch / Hikes / Coffee Shops off screen. Hikes + Coffee Shops left out: no matching glyph
    // in res yet. Real list is server/locale driven (an India-locale recording had Petrol Pumps / Railway Stations / Lunch).
    val findNearby = listOf(
        R.drawable.sf_fork_knife to "Restaurants",
        R.drawable.sf_fork_knife to "Fast Food",
        R.drawable.sf_fuelpump_fill to "Gas Stations",
        R.drawable.sf_fork_knife to "Lunch",
    )
    const val recentsMax = 10
    // sheetGrabber (screenshot + HIG "include a grabber in a resizable sheet"); size/colour not REA-traced.
    val grabberWidth = 36.dp
    val grabberHeight = 5.dp
    val grabberTop = 1.dp                 // sits on the top edge, adds no height (user 2026-11-29)
    val grabberColor get() = MapsAppearance.foreground.copy(alpha = 0.30f)
    // Screenshot layout: floating bar inset from the screen edges (recording shows map on all sides).
    val floatingInset = 16.dp              // = control edge inset, so bar, binoculars and the right pill share one edge (recording)
    val controlsGap = 8.dp                 // binoculars / right pill sit this far above the floating bar (recording)
    val pillDividerWidth = 28.dp
}

/** Strings from rea/strings_en.json (Localizable). */
internal object ExtrasStrings {
    const val findNearby = "Find Nearby"   // [Offline Route Planning] Find Nearby
    const val aqi = "AQI"                  // AQI
    const val lookAround = "Look Around"   // Look Around [Accessibility]
}

data class RecentEntry(val id: String, val label: String, val placeId: String? = null)

/** Purpose: one newest-first history of queries and exact visited place IDs for both Recents surfaces.
 * Invocation: startup, search submit, PlaceSearch.select, row Remove and Clear history.
 * Contract: JSON v2 preserves stable entry IDs; legacy newline entries migrate as queries without inventing place IDs.
 * The old key is retained; a persisted empty v2 array prevents cleared history returning on restart.
 * Existing ten-entry limit applies on new additions; same-name places stay distinct by place ID.
 * Verification: source/syntax review; Android migration/restart and UI acceptance pending. */
object RecentSearches {
    private const val PREFS = "iosmaps_recents"
    private const val KEY = "items"
    private const val KEY_V2 = "entries_v2"
    val items = mutableStateListOf<RecentEntry>()

    fun load(context: Context) {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val encoded = prefs.getString(KEY_V2, null)
        val loaded = if (encoded == null) {
            prefs.getString(KEY, "").orEmpty().split('\n').filter { it.isNotBlank() }
                .mapIndexed { index, query -> RecentEntry("legacy:$index", query) }
        } else {
            val array = JSONArray(encoded)
            (0 until array.length()).map { i -> array.getJSONObject(i).let {
                RecentEntry(it.getString("id"), it.getString("label"), it.optString("placeId").takeIf { id -> id.isNotEmpty() })
            } }
        }
        items.clear(); items.addAll(loaded)
        if (encoded == null) save(context)
    }

    fun add(context: Context, query: String) {
        val q = query.trim(); if (q.isEmpty()) return
        val existing = items.firstOrNull { it.placeId == null && it.label == q }
        put(context, existing ?: RecentEntry(UUID.randomUUID().toString(), q))
    }

    fun addPlace(context: Context, place: PlaceResult) = put(context, RecentEntry("place:${place.id}", place.name, place.id))

    private fun put(context: Context, entry: RecentEntry) {
        items.removeAll { it.id == entry.id }; items.add(0, entry)
        while (items.size > ExtrasProvisional.recentsMax) items.removeAt(items.lastIndex)
        save(context)
        DiagLog.post("recent added count=${items.size}")
    }

    fun remove(context: Context, id: String) { items.removeAll { it.id == id }; save(context) }
    fun clear(context: Context) { items.clear(); save(context) }

    private fun save(context: Context) {
        val array = JSONArray()
        items.forEach { array.put(JSONObject().put("id", it.id).put("label", it.label).put("placeId", it.placeId)) }
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_V2, array.toString()).apply()
    }
}

/** Mic inside the search field: opens the system speech recogniser and puts the text into the query. */
@Composable
internal fun SearchMicButton(onText: (String) -> Unit) {
    val context = LocalContext.current
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { r ->
        val text = r.data?.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS)?.firstOrNull()
        DiagLog.post("mic result code=${r.resultCode} hasText=${text != null}")
        if (r.resultCode == Activity.RESULT_OK && text != null) onText(text)
    }
    Image(
        painterResource(R.drawable.sf_microphone_fill), contentDescription = "Dictation",
        modifier = Modifier
            .height(ExtrasProvisional.micSymbol)
            .clickable {
                val intent = Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
                    .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
                try {
                    launcher.launch(intent); DiagLog.post("mic launch")
                } catch (e: ActivityNotFoundException) {
                    DiagLog.post("mic no recogniser: ${e.message}")
                    Toast.makeText(context, "Speech input isn't available on this device", Toast.LENGTH_SHORT).show()
                }
            },
        colorFilter = ColorFilter.tint(Verified_placeholderColor),
    )
}

/** Purpose/Visual: existing circular X at the search header's right edge.
 * Invocation: SearchHeader accessory crossfade. Contract: outgoing content retains appearance but disables clicks.
 * Verification: source ownership review; real touch/transition acceptance pending. */
@Composable
internal fun SearchCloseButton(onClick: () -> Unit, enabled: Boolean = true) {
    Box(
        Modifier
            .size(if (DevFlags.screenshotLayout) 36.dp else ExtrasProvisional.closeButton) // same as avatar so the thin bar keeps its height while searching
            .shadow(6.dp, CircleShape, clip = false, ambientColor = Color.Black.copy(alpha = 0.20f), spotColor = Color.Black.copy(alpha = 0.32f)) // more visible (user 2026-11-30)
            .clip(CircleShape)
            .background(ExtrasProvisional.closeColor)
            .clickable(enabled = enabled) { DiagLog.post("search close tap"); onClick() },
        contentAlignment = Alignment.Center,
    ) {
        Image(
            painterResource(R.drawable.sf_xmark), contentDescription = "Close",
            modifier = Modifier.size(ExtrasProvisional.closeSymbol),
            colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)),
        )
    }
}

/** Look Around (binoculars) map button, bottom-left above the card. Tap = Look Around (LookAroundViewer.kt) at the
 *  selected place, else the user's current location; the circle expands into the full-screen viewer from these bounds.
 * Purpose/Contract: Foundation combinedClickable exposes the same tap/long-press to touch, keyboard and accessibility.
 * MainScreen disables both actions while this control is fully hidden; placement/semantics are owned there.
 * Invocation: MainScreen. Existing source-bounds, place/current-location fallback and developer long-press retained.
 * Visual: original circle/image with no new indication or haptic; semantics identify it as a button.
 * Verification: source action/API review; Android/TalkBack/keyboard and gesture acceptance pending. */
@Composable
internal fun LookAroundButton(modifier: Modifier, enabled: Boolean = true) {
    val context = LocalContext.current
    Box(
        modifier
            .size(ExtrasProvisional.lookAroundButton)
            .glass(CircleShape) // liquid-glass look (IosChrome)
            .onGloballyPositioned { LookAroundState.sourceBounds = it.boundsInWindow() }
            // tap = Look Around; long-press = developer flag: place-card mode
            .combinedClickable(
                    enabled = enabled,
                    interactionSource = null, indication = null, role = Role.Button, hapticFeedbackEnabled = false,
                    onLongClickLabel = "Switch place-card layout",
                    onLongClick = { DevFlags.togglePlaceMode(context) },
                    onClick = {
                        val p = PlaceSearch.selectedPlace
                        DiagLog.post("look around tap place=${p != null}")
                        // no place selected → the user's current location (same point the pre-download used); map centre only if no fix
                        val here = PlaceSearch.userProvider() ?: (MapChromeState.latitude to MapChromeState.longitude)
                        if (p != null) LookAroundState.openAt(p.lat, p.lon) else LookAroundState.openAt(here.first, here.second)
                    },
                ),
        contentAlignment = Alignment.Center,
    ) {
        Image(
            painterResource(R.drawable.sf_binoculars_fill), contentDescription = ExtrasStrings.lookAround,
            modifier = Modifier.height(ExtrasProvisional.lookAroundSymbol),
            colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)),
        )
    }
}

/** sheetGrabber — small grey capsule centred at the very top of the floating bar (drawn over the header's top padding). */
@Composable
internal fun SheetGrabber(modifier: Modifier) {
    Box(
        modifier
            .padding(top = ExtrasProvisional.grabberTop)
            .size(ExtrasProvisional.grabberWidth, ExtrasProvisional.grabberHeight)
            .clip(CircleShape)
            .background(ExtrasProvisional.grabberColor),
    )
}

/** Current conditions for the badge; any field may be missing (Open-Meteo can return null). */
data class WeatherNow(val tempDegrees: Int?, val weatherCode: Int?, val isDay: Boolean, val usAqi: Int?)

/**
 * Open-Meteo (no key). Contract read 2026-11-29: forecast `current.temperature_2m` (double),
 * `current.weather_code` (WMO int), `current.is_day` (0/1); air-quality `current.us_aqi` (int).
 * Blocking — call off the main thread. Returns null only if the forecast call fails; AQI failure
 * just leaves usAqi null.
 */
object WeatherFetch {
    fun fetch(lat: Double, lon: Double): WeatherNow? {
        val unit = if (Locale.getDefault().country in setOf("US", "LR", "MM")) "fahrenheit" else "celsius"
        val f = getJson("https://api.open-meteo.com/v1/forecast?latitude=$lat&longitude=$lon&current=temperature_2m,weather_code,is_day&temperature_unit=$unit")
            ?.optJSONObject("current") ?: return null
        val a = getJson("https://air-quality-api.open-meteo.com/v1/air-quality?latitude=$lat&longitude=$lon&current=us_aqi")
            ?.optJSONObject("current")
        return WeatherNow(
            tempDegrees = if (f.isNull("temperature_2m")) null else Math.round(f.getDouble("temperature_2m")).toInt(),
            weatherCode = if (f.isNull("weather_code")) null else f.getInt("weather_code"),
            isDay = f.optInt("is_day", 1) == 1,
            usAqi = if (a == null || a.isNull("us_aqi")) null else a.getInt("us_aqi"),
        )
    }

    private fun getJson(url: String): JSONObject? = try {
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 10_000; c.readTimeout = 10_000
        try {
            if (c.responseCode != 200) { DiagLog.post("weather http ${c.responseCode}"); null }
            else JSONObject(c.inputStream.bufferedReader().use { it.readText() })
        } finally { c.disconnect() }
    } catch (e: Exception) {
        DiagLog.post("weather fetch failed: ${e.javaClass.simpleName} ${e.message}"); null
    }
}

/** WMO weather code → original SF symbol. */
private fun weatherIcon(code: Int?, isDay: Boolean): Int = when (code) {
    0 -> if (isDay) R.drawable.sf_sun_max_fill else R.drawable.sf_moon_fill
    1, 2 -> if (isDay) R.drawable.sf_cloud_sun_fill else R.drawable.sf_moon_fill
    45, 48 -> R.drawable.sf_cloud_fog_fill
    in 51..67, in 80..82 -> R.drawable.sf_cloud_rain_fill
    in 71..77, 85, 86 -> R.drawable.sf_cloud_snow_fill
    in 95..99 -> R.drawable.sf_cloud_bolt_rain_fill
    else -> R.drawable.sf_cloud_fill
}

/** US AQI category colours (EPA bands). */
private fun aqiColor(aqi: Int): Color = when {
    aqi <= 50 -> Color(0xFF34C759)
    aqi <= 100 -> Color(0xFFFFCC00)
    aqi <= 150 -> Color(0xFFFF9500)
    aqi <= 200 -> Color(0xFFFF3B30)
    aqi <= 300 -> Color(0xFFAF52DE)
    else -> Color(0xFF7E0023)
}

/** Weather badge, top-left (screenshot: "☀ 31°" over "AQI 105 ●"). Hidden until data arrives. */
@Composable
internal fun WeatherBadge(weather: WeatherNow?, modifier: Modifier) {
    val temp = weather?.tempDegrees ?: return
    Column(
        modifier
            .glass(RoundedCornerShape(ExtrasProvisional.weatherCorner)) // liquid-glass look (IosChrome)
            .padding(horizontal = ExtrasProvisional.weatherPadH, vertical = ExtrasProvisional.weatherPadV),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Image(
                painterResource(weatherIcon(weather.weatherCode, weather.isDay)), contentDescription = null,
                modifier = Modifier.height(ExtrasProvisional.weatherSymbol),
                colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)),
            )
            Spacer(Modifier.width(4.dp))
            BasicText("$temp°", style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = ExtrasProvisional.weatherTempSize, fontWeight = FontWeight.SemiBold))
        }
        weather.usAqi?.let { aqi ->
            Row(verticalAlignment = Alignment.CenterVertically) {
                BasicText("${ExtrasStrings.aqi} $aqi", style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = ExtrasProvisional.weatherAqiSize))
                Spacer(Modifier.width(3.dp))
                Box(Modifier.size(6.dp).clip(CircleShape).background(aqiColor(aqi)))
            }
        }
    }
}

/**
 * Search-state body for the screenshot layout: "Recents ›" grouped box (only when there are
 * recents), then "Find Nearby" grouped box. History opens exact places or submits saved queries;
 * Find Nearby still submits its label. Both history surfaces reuse the same row actions.
 */
internal fun androidx.compose.foundation.lazy.LazyListScope.SearchSuggestions(onPick: (String) -> Unit, history: RecentHistoryActions) {
        // Purpose/Invocation: focused-search sections share the card's vertical lazy viewport.
        // Contract: stable section/history keys; horizontal chips/pager stay intact, dialogs live outside lazy items.
        // Visual: same horizontal inset, section order and gaps. Verification: PSI/source; device measure cost pending.
        // searchChips (user iOS 26 screenshot 2026-12-04): Find Nearby as capsule chips above Recents ("Fast Food · Dinner · Gas Stations").
        if (LiveTune.iosSearchLook) item(key = "searchChips") { DbgCompose("searchChips") { Row(Modifier.fillMaxWidth().padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp).horizontalScroll(rememberScrollState()).padding(bottom = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            ExtrasProvisional.findNearby.forEach { (icon, label) ->
                // chip height 44 pt (sim tree: every chip 44.0 tall), LiveTune.searchChipHeightDp
                Row(Modifier.height(LiveTune.searchChipHeightDp.dp).clip(CircleShape).background(ExtrasProvisional.groupColor).clickable { DiagLog.post("search chip tap $label"); onPick(label) }
                    .padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    Image(painterResource(icon), contentDescription = null, modifier = Modifier.height(15.dp), colorFilter = ColorFilter.tint(searchIconColor(icon)))
                    Spacer(Modifier.width(6.dp))
                    BasicText(label, style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = 15.sp, fontWeight = FontWeight.SemiBold))
                }
            }
        } } }
        // iOS focused search order (sim 003_A_search_focused_from_resting): chips, tip card, Suggested Places. Where iOS
        // puts Recents once there are some is not captured (fresh sim has none); ours stay below. SuggestedPlaces.kt.
        if (LiveTune.iosSearchLook) {
            item(key = "searchTip") { Box(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) { SearchTipCard() } }
            item(key = "suggestedPlaces") { Column(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) { SuggestedPlacesSection() } }
        }
        if (RecentSearches.items.isNotEmpty()) {
            item(key = "searchRecentsTitle") { Box(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) { GroupTitle(Verified_recentsTitle, chevron = true) } }
            RecentHistoryGroup(history)
            item(key = "searchRecentsGap") { Spacer(Modifier.height(16.dp)) }
        }
        if (!LiveTune.iosSearchLook) { // previous look: Find Nearby grouped rows below Recents
            item(key = "nearbyTitle") { Box(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) { GroupTitle(ExtrasStrings.findNearby, chevron = false) } }
            groupItems(ExtrasProvisional.findNearby, { it.first }, { it.second }, { it.second }, { onPick(it.second) }, prefix = "nearby:")
        }
}

/** Chip glyph colours matched by eye to the user's iOS 26 screenshot (orange food, blue fuel); not read from iOS code. */
internal fun searchIconColor(icon: Int): Color = when (icon) {
    R.drawable.sf_fuelpump_fill -> Color(0xFF0A84FF)
    R.drawable.sf_fork_knife -> Color(0xFFFF9500)
    R.drawable.sf_tram_fill -> Color(0xFF5E5CE6)
    else -> ChromeGlass.blue
}

@Composable
private fun GroupTitle(text: String, chevron: Boolean) {
    Row(Modifier.padding(start = 4.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(text, style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = 15.sp, fontWeight = FontWeight.SemiBold))
        if (chevron) {
            Spacer(Modifier.width(4.dp))
            Image(painterResource(R.drawable.sf_chevron_right), contentDescription = null, modifier = Modifier.height(11.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
        }
    }
}

/** Purpose/Visual: existing rounded grouped rows, optionally with a trailing More button.
 * Invocation: Recents and Find Nearby. Contract: stable caller keys and typed callbacks avoid display-name lookup;
 * row and More invoke separate actions. Existing colour/spacing/icons retained.
 * Verification: source/caller/syntax review; real touch and row-removal acceptance pending. */
internal fun <T> androidx.compose.foundation.lazy.LazyListScope.groupItems(rows: List<T>, icon: (T) -> Int, title: (T) -> String, itemKey: (T) -> String, onPick: (T) -> Unit, onMore: ((T) -> Unit)? = null, prefix: String) {
        items(rows.size, key = { prefix + itemKey(rows[it]) }, contentType = { "historyRow" }) { i ->
            val item = rows[i]
            val top = if (i == 0) ExtrasProvisional.groupCorner else 0.dp
            val bottom = if (i == rows.lastIndex) ExtrasProvisional.groupCorner else 0.dp
            Box(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) {
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(topStart = top, topEnd = top, bottomStart = bottom, bottomEnd = bottom)).background(ExtrasProvisional.groupColor)) {
            val text = title(item)
            Row(
                Modifier.fillMaxWidth().height(ExtrasProvisional.rowHeight)
                    .clickable { DiagLog.post("suggestion tap index=$i"); onPick(item) }
                    .padding(horizontal = 12.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(Modifier.width(28.dp), contentAlignment = Alignment.Center) {
                    Image(painterResource(icon(item)), contentDescription = null, modifier = Modifier.height(ExtrasProvisional.rowSymbol), colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)))
                }
                Spacer(Modifier.width(12.dp))
                BasicText(text, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = ExtrasProvisional.rowTextSize))
                if (onMore != null) Box(Modifier.size(ExtrasProvisional.rowHeight).clickable(role = Role.Button) { onMore(item) }, contentAlignment = Alignment.Center) {
                    Image(painterResource(R.drawable.sf_ellipsis), "More for $text", Modifier.height(4.dp), colorFilter = ColorFilter.tint(ChromeGlass.blue))
                }
            }
            if (i < rows.lastIndex) Box(Modifier.fillMaxWidth().padding(start = 52.dp).height(0.5.dp).background(ExtrasProvisional.dividerColor))
            }
            }
        }
}

/** Purpose/Visual: shared Recents group with per-row More/Remove and a Clear history action.
 * Invocation: home and search-state Recents. Contract: saved places open by ID; legacy queries retain normal search.
 * Clear requires explicit confirmation; removal targets one stable entry ID and persists through the existing owner.
 * Verification: source/syntax review; Android history migration/persistence and real UI acceptance pending. */
internal fun androidx.compose.foundation.lazy.LazyListScope.RecentHistoryGroup(actions: RecentHistoryActions) {
    groupItems(RecentSearches.items, { R.drawable.sf_magnifyingglass }, { it.label }, { it.id },
        onPick = actions.pick, onMore = actions.more, prefix = "recent:")
    item(key = "clearHistory") { Box(Modifier.padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) {
        CollectionAction("Clear history", onClick = actions.clear)
    } }
}

internal class RecentHistoryActions(val pick: (RecentEntry) -> Unit, val more: (RecentEntry) -> Unit, val clear: () -> Unit)

/** Purpose/Invocation: retain Recents dialogs independently of viewport row composition in either card body.
 * Contract: same exact-ID Remove/Clear and query/place actions; latest query callback is read when tapped.
 * Visual: existing More and Clear confirmation dialogs. Verification: PSI/caller review; real taps pending. */
@Composable
internal fun rememberRecentHistoryActions(onPickQuery: (String) -> Unit): RecentHistoryActions {
    val context = LocalContext.current
    var moreEntry by remember { mutableStateOf<RecentEntry?>(null) }
    var clearRequested by remember { mutableStateOf(false) }
    val pickQuery = androidx.compose.runtime.rememberUpdatedState(onPickQuery)
    moreEntry?.let { entry ->
        CollectionDialog(entry.label, { moreEntry = null }) {
            CollectionAction("Remove") { RecentSearches.remove(context, entry.id); moreEntry = null }
            CollectionAction("Cancel") { moreEntry = null }
        }
    }
    if (clearRequested) CollectionDialog("Clear history?", { clearRequested = false }) {
        CollectionAction("Clear history") { RecentSearches.clear(context); clearRequested = false }
        CollectionAction("Cancel") { clearRequested = false }
    }
    return remember(context) { RecentHistoryActions(
        { entry -> entry.placeId?.let(PlaceSearch::openPlaceId) ?: pickQuery.value(entry.label) },
        { moreEntry = it }, { clearRequested = true },
    ) }
}

// Mirrors of MainScreen's private Verified values used here (Verified is file-private there).
internal val Verified_placeholderColor get() = MapsAppearance.foreground.copy(alpha = 0.40f) // H04 SearchBarPlaceHolderColorKey (light)
internal const val Verified_recentsTitle = "Recents"                    // H09 [Proactive Tray] Recents Section
