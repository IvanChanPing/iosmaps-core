package com.iosmaps.rea

import com.iosmaps.core.R

import android.content.Context
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.Looper
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PageSize
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale

/**
 * Suggested Places + "Search The Way You Talk" tip — the two big blocks iOS shows when you tap the search field
 * (iOS 26 sim 2026-12-05, iPhone 17 Pro light, 003_A_search_focused_from_resting + its element dump):
 *  - searchTipCard: white rounded card under the chips, blue search glyph on the left, bold "Search The Way You Talk",
 *    grey 'Use natural language for searches like "Find cafes with free Wi-Fi."', grey round X top-right (dismiss is
 *    remembered). Our search sends the text to Google Places text search, which takes plain-language queries too.
 *  - suggestedPlacesCard: bold "Suggested Places" title, then a white rounded card with 2 rows per page, swiped
 *    sideways (next page peeks at the right edge). Row (370x89 pt): 64 pt rounded photo, name (17 semibold), grey
 *    "Type · distance · $$", grey "Open till 6 PM · ★ 4.5", "…" on the right. Tapping a row (or its "…") opens the
 *    place card. iOS's "…" menu was not captured, so here it opens the place too.
 * Data since 2026-12-23: iPhone Maps search ("Restaurants" around the fix, fromApple); below = the older Google fallback.
 * Places API (New) places:searchNearby around the user's fix (map centre when there is no fix), restaurants /
 * cafes / bakeries, ranked by POPULARITY, 6 results. Contract read with curl 2026-12-05 (Mission, SF): places[] with
 * id, displayName.text, primaryTypeDisplayName.text, location, formattedAddress, priceLevel ("PRICE_LEVEL_INEXPENSIVE"),
 * rating, currentOpeningHours.openNow + nextCloseTime / nextOpenTime (UTC ISO), photos[].name; every field can be
 * missing. iOS mixes in its own sources (OpenTable / Yelp ratings, thumbs-up %); ours are Google ratings.
 * Refresh: at most every 10 min or after moving > 1 km. Logs "suggested places ..." (DiagLog auto-upload).
 * Hooks: LiveTune.suggestedPlaces, searchTip, suggestedCount, suggestedCardCornerDp. Status: unbuilt, uncompiled.
 */
data class SuggestedPlace(val place: PlaceResult, val price: String?, val rating: Double?, val openLine: String?, val photoName: String?)

object SuggestedPlacesStore {
    private val main = Handler(Looper.getMainLooper())
    val items = mutableStateListOf<SuggestedPlace>()
    val thumbs = mutableStateMapOf<String, ImageBitmap>()
    private var loadedAt = 0L
    private var loadedAt0: Pair<Double, Double>? = null
    @Volatile private var loading = false
    private const val MASK = "places.id,places.displayName,places.primaryTypeDisplayName,places.location,places.formattedAddress," +
        "places.priceLevel,places.rating,places.currentOpeningHours.openNow,places.currentOpeningHours.nextCloseTime," +
        "places.currentOpeningHours.nextOpenTime,places.photos.name"

    fun load() {
        val at = PlaceSearch.userProvider() ?: PlaceSearch.biasProvider() ?: run { DiagLog.post("suggested places skipped: no location"); return }
        val prev = loadedAt0
        val moved = prev == null || distanceM(prev, at) > 1000f
        if (loading || (!moved && System.currentTimeMillis() - loadedAt < 10 * 60_000L && items.isNotEmpty())) return
        loading = true
        val body = JSONObject()
            .put("includedTypes", org.json.JSONArray(listOf("restaurant", "cafe", "bakery")))
            .put("maxResultCount", LiveTune.suggestedCount)
            .put("rankPreference", "POPULARITY")
            .put("locationRestriction", JSONObject().put("circle", JSONObject()
                .put("center", JSONObject().put("latitude", at.first).put("longitude", at.second)).put("radius", 2000.0)))
        Thread {
            // iPhone Maps search first (owner 2026-12-23: this section was missing; this app has no Google key), Google only
            // when Apple gave nothing and a key exists.
            val apple = fromApple(at)
            val json = if (apple.isEmpty()) PlaceSearch.searchNearby(body, MASK) else null
            val arr = json?.optJSONArray("places")
            val list = apple.ifEmpty { (0 until (arr?.length() ?: 0)).mapNotNull { parse(arr!!.optJSONObject(it)) } }
            DiagLog.post("suggested places n=${list.size} apple=${apple.size} ok=${apple.isNotEmpty() || json != null}")
            main.post {
                loading = false
                if (apple.isEmpty() && json == null) return@post
                items.clear(); items.addAll(list); loadedAt = System.currentTimeMillis(); loadedAt0 = at
            }
            list.forEach { s ->
                val name = s.photoName ?: return@forEach
                if (thumbs.containsKey(s.place.id)) return@forEach
                val bytes = if (name.startsWith("https://")) webPhoto(name) else PlaceSearch.photoBytes(name)
                val bmp = bytes?.let(::smallBitmap)?.asImageBitmap()
                if (bmp != null) main.post { thumbs[s.place.id] = bmp } else DiagLog.post("suggested places photo failed")
            }
        }.start()
    }

    /** Blocking: food places around [at] from the iPhone Maps search (IosPlaceSearch), with photo, rating, price and hours. */
    private fun fromApple(at: Pair<Double, Double>): List<SuggestedPlace> = try {
        com.example.applemaps.map.AppleBrowseClient.category("Restaurants", at.first, at.second)?.places.orEmpty()
            .mapNotNull { b ->
                val muid = b.id.toULongOrNull() ?: return@mapNotNull null
                val p = b.place
                val next = p.nextTransition
                val open = when {
                    next != null && next.startsWith("Closes ") -> "Open till " + next.removePrefix("Closes ").replace(":00", "")
                    next != null -> next.replace(":00", "")
                    p.open == true -> "Open"; p.open == false -> "Closed"; else -> null
                }
                SuggestedPlace(PlaceResult(AppleSearch.ID_PREFIX + muid, p.name, p.address.ifBlank { null }, p.category.ifBlank { null }, p.lat, p.lon),
                    p.priceLevel?.takeIf { it in 1..4 }?.let { "$".repeat(it) }, p.rating?.takeIf { it > 0 }, open, p.photoUrls.firstOrNull())
            }.take(LiveTune.suggestedCount)
    } catch (e: Exception) { DiagLog.post("suggested places apple failed ${e.javaClass.simpleName} ${e.message?.take(120)}"); emptyList() }

    /** Decodes at roughly thumbnail size (64 dp row photo), so a full-size original never sits in memory. */
    private fun smallBitmap(b: ByteArray): android.graphics.Bitmap? {
        val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(b, 0, b.size, o)
        var n = 1; while (minOf(o.outWidth, o.outHeight) / (n * 2) >= 250) n *= 2
        return BitmapFactory.decodeByteArray(b, 0, b.size, BitmapFactory.Options().apply { inSampleSize = n })
    }

    /** Blocking: one photo from its web address (Apple's results carry direct image links). */
    private fun webPhoto(url: String): ByteArray? = try {
        // Apple's image host serves any size asked for in the name; the row shows 64 dp
        val c = java.net.URL(url.replace("/1200x1200bb.", "/300x300bb.")).openConnection() as java.net.HttpURLConnection
        c.connectTimeout = 10_000; c.readTimeout = 15_000
        try { if (c.responseCode == 200) c.inputStream.use { it.readBytes() } else null } finally { c.disconnect() }
    } catch (e: Exception) { null }

    private fun parse(o: JSONObject?): SuggestedPlace? {
        o ?: return null
        val loc = o.optJSONObject("location") ?: return null
        if (!loc.has("latitude") || !loc.has("longitude") || o.optString("id").isEmpty()) return null
        val place = PlaceResult(
            id = o.optString("id"),
            name = o.optJSONObject("displayName")?.optString("text")?.takeIf { it.isNotEmpty() } ?: return null,
            address = o.optString("formattedAddress").takeIf { it.isNotEmpty() },
            type = o.optJSONObject("primaryTypeDisplayName")?.optString("text")?.takeIf { it.isNotEmpty() },
            lat = loc.getDouble("latitude"), lon = loc.getDouble("longitude"),
        )
        val price = when (o.optString("priceLevel")) {
            "PRICE_LEVEL_INEXPENSIVE" -> "$"; "PRICE_LEVEL_MODERATE" -> "$$"
            "PRICE_LEVEL_EXPENSIVE" -> "$$$"; "PRICE_LEVEL_VERY_EXPENSIVE" -> "$$$$"; else -> null
        }
        val rating = if (o.has("rating")) o.optDouble("rating").takeIf { !it.isNaN() && it > 0 } else null
        val hours = o.optJSONObject("currentOpeningHours")
        val openLine = hours?.let { h ->
            when {
                !h.has("openNow") -> null
                h.optBoolean("openNow") -> h.optString("nextCloseTime").takeIf { it.isNotEmpty() }?.let { "Open till ${clock(it)}" } ?: "Open"
                else -> h.optString("nextOpenTime").takeIf { it.isNotEmpty() }?.let { "Opens ${clock(it)}" } ?: "Closed"
            }
        }
        val photo = o.optJSONArray("photos")?.optJSONObject(0)?.optString("name")?.takeIf { it.isNotEmpty() }
        return SuggestedPlace(place, price, rating, openLine, photo)
    }

    /** "2026-12-06T02:00:00Z" -> "6 PM" / "9:30 AM" in the phone's time zone (iOS drops ":00"). Unparseable -> "". */
    private fun clock(iso: String): String = runCatching {
        val t = Instant.parse(iso).atZone(ZoneId.systemDefault())
        DateTimeFormatter.ofPattern(if (t.minute == 0) "h a" else "h:mm a", Locale.US).format(t)
    }.getOrDefault("")

    private fun distanceM(a: Pair<Double, Double>, b: Pair<Double, Double>): Float {
        val r = FloatArray(1); android.location.Location.distanceBetween(a.first, a.second, b.first, b.second, r); return r[0]
    }
}

/** searchTipCard — see file header. Dismiss (grey X) is stored in prefs "search_tip" so it stays gone. */
@Composable
internal fun SearchTipCard() {
    val ctx = LocalContext.current
    val prefs = remember(ctx) { ctx.getSharedPreferences("search_tip", Context.MODE_PRIVATE) }
    var shown by remember { mutableStateOf(!prefs.getBoolean("natural_dismissed", false)) }
    if (!LiveTune.searchTip || !shown) return
    Row(Modifier.fillMaxWidth().padding(bottom = 16.dp).clip(RoundedCornerShape(LiveTune.suggestedCardCornerDp.dp))
        .background(MapsAppearance.panel).padding(start = 16.dp, top = 16.dp, end = 12.dp, bottom = 16.dp)) {
        Image(painterResource(R.drawable.sf_magnifyingglass), null, Modifier.padding(top = 14.dp).size(36.dp), colorFilter = ColorFilter.tint(Color(0xFF0088FF)))
        Spacer(Modifier.width(14.dp))
        Column(Modifier.weight(1f)) {
            BasicText("Search The Way You Talk", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.foreground))
            Spacer(Modifier.height(2.dp))
            BasicText("Use natural language for searches like \"Find cafes with free Wi-Fi.\"", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.secondary))
        }
        Box(Modifier.size(30.dp).clip(CircleShape).background(ExtrasProvisional.groupColor).clickable(role = Role.Button) {
            DiagLog.post("search tip dismissed"); prefs.edit().putBoolean("natural_dismissed", true).apply(); shown = false
        }, contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(11.dp), colorFilter = ColorFilter.tint(MapsAppearance.secondary))
        }
    }
}

/** suggestedPlacesCard — see file header. Empty (nothing loaded / no location / request failed) -> nothing drawn. */
@Composable
internal fun SuggestedPlacesSection() {
    if (!LiveTune.suggestedPlaces) return
    LaunchedEffect(Unit) { SuggestedPlacesStore.load() }
    val items = SuggestedPlacesStore.items
    if (items.isEmpty()) return
    val pages = items.chunked(2)
    BasicText("Suggested Places", Modifier.padding(start = 4.dp, bottom = 10.dp),
        style = TextStyle(fontFamily = MapsTypography.family, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
    val pager = rememberPagerState { pages.size }
    // The section sits inside the sheet's 16 dp side padding; the pager bleeds to the edges so the next page can peek.
    HorizontalPager(pager, Modifier.fillMaxWidth().padding(bottom = 16.dp), contentPadding = PaddingValues(end = 24.dp),
        pageSpacing = 8.dp, pageSize = PageSize.Fill) { p ->
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(LiveTune.suggestedCardCornerDp.dp)).background(MapsAppearance.panel)) {
            pages[p].forEachIndexed { i, s ->
                if (i > 0) Box(Modifier.padding(start = 88.dp, end = 16.dp).fillMaxWidth().height(0.5.dp).background(MapsAppearance.secondary.copy(alpha = 0.3f)))
                SuggestedRow(s)
            }
        }
    }
}

@Composable
private fun SuggestedRow(s: SuggestedPlace) {
    val focus = androidx.compose.ui.platform.LocalFocusManager.current
    // Keyboard down first (the search field is focused on this screen), then the same direct-open path as the Places tiles.
    val open = { DiagLog.post("suggested place tap"); focus.clearFocus(force = true); PlaceSearch.openPlace(s.place) }
    val user = PlaceSearch.userProvider()
    val line2 = listOfNotNull(s.place.type, user?.let { u -> formatDistance(u, s.place) }, s.price).joinToString(" · ")
    val line3 = listOfNotNull(s.openLine, s.rating?.let { "★ " + String.format(Locale.US, "%.1f", it) }).joinToString(" · ")
    val grey = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = MapsAppearance.secondary)
    Row(Modifier.fillMaxWidth().height(89.dp).clickable(role = Role.Button, onClick = open).padding(start = 12.dp, end = 12.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(64.dp).clip(RoundedCornerShape(14.dp)).background(ExtrasProvisional.groupColor)) {
            SuggestedPlacesStore.thumbs[s.place.id]?.let { Image(it, s.place.name, Modifier.size(64.dp), contentScale = ContentScale.Crop) }
        }
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            BasicText(s.place.name, maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.foreground))
            if (line2.isNotEmpty()) BasicText(line2, maxLines = 1, overflow = TextOverflow.Ellipsis, style = grey)
            if (line3.isNotEmpty()) BasicText(line3, maxLines = 1, overflow = TextOverflow.Ellipsis, style = grey)
        }
        Box(Modifier.size(28.dp).clickable(role = Role.Button, onClick = open), contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.sf_ellipsis), "More", Modifier.width(19.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
        }
    }
}
