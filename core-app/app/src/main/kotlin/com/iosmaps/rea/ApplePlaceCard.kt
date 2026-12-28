package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.animation.*
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.example.applemaps.map.AirportDetails
import com.example.applemaps.map.Place
import com.example.applemaps.map.PlaceAccessPoint
import com.example.applemaps.map.PlaceAmenity
import com.example.applemaps.map.RatingCategory
import com.example.applemaps.map.RelatedPlace
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

/** What [PlaceSheet] needs from this app: day or night, card background, picture loader, map icon and search of a related place. */
internal val sheetNight: Boolean get() = MapsAppearance.night
internal val sheetPanel: Color get() = if (MapsAppearance.night) MapsAppearance.panel else Color(PlaceSheetTune.panelLight)
@Composable internal fun SheetImage(url: String, modifier: Modifier, scale: ContentScale) = RemoteImage(url, modifier, scale)
internal fun relatedBadge(p: RelatedPlace): Int = placeGlyph(null, p.poiType)
internal fun openRelated(p: RelatedPlace) = PlaceSearch.search(p.name)

/** The sections below the photos. Most are drawn by PlaceSheet.kt with the sizes of the real iPhone card (2026-12-28); this file keeps
 * the list and its order, the box for several ratings, the airport parts and the source line. Data is iOS (Apple) only; related
 * places open by a search for their name. */
/** applePlaceSectionList — the same sections, as (key, content) pairs, so the place card can show them in a LazyColumn
 * (Codex lag review 2026-12-05 item 1: trace slice 413978 measured 87 text nodes / 13.5 ms because every section was
 * composed on entry). ApplePlaceSections (eager Column) and IosChrome.placeBodyItems (lazy) both use this list. */
internal fun applePlaceSectionList(place: Place, onDirections: () -> Unit): List<Pair<String, @Composable () -> Unit>> {
    val out = ArrayList<Pair<String, @Composable () -> Unit>>()
    fun add(key: String, content: @Composable () -> Unit) { out += key to content }
    val hasContact = place.website != null || place.phone != null || place.address.isNotBlank()
    val hasHours = place.hours != null || place.weeklyHours.isNotEmpty()
    if (hasHours) add("hours") { SheetHours(place) }
    if (hasContact) add("details") { SheetDetails(place, onDirections) }
    place.description?.let { text -> add("about") { SheetAbout(text, place.aboutAttribution?.text, place.aboutAttribution?.uri) } }
    // One overall rating is a tile in the opinions row; several topics get their own box.
    if (place.ratingCategories.size > 1) add("ratings") { RatingsBox(place.ratingCategories) }
    val amenities = place.amenityDetails.ifEmpty { place.amenities.map(::PlaceAmenity) }
    if (amenities.isNotEmpty()) add("goodToKnow") { SheetAmenities(amenities, place.amenityVisibleCount) }
    sheetActions(place, LiveTune.orderInTopRow).takeIf { it.isNotEmpty() }?.let { add("actions") { SheetActions(it) } }
    if (sheetHasOpinions(place)) add("reviews") { SheetOpinions(place) }
    if (place.guides.isNotEmpty()) add("guides") { SheetGuides(place.guides) }
    // With the iOS round-icon grid on (IosChrome, above the photos) the old Directory chips/panels are not shown: iOS has none.
    place.airportDetails?.takeIf { !LiveTune.airportGrid }?.let { a -> add("airport") { AirportDirectory(a) } }
    if (place.relatedPlaces.isNotEmpty()) add("alsoHere") { SheetRelated(place.relatedPlaces) }
    add("source") { SourceLine(place) }
    if (LiveTune.placeBottomButtons && (PlaceSearch.selectedPlace != null || LiveTune.claimButton && place.phone != null))
        add("bottomButtons") { SheetBottomButtons(place, LiveTune.claimButton) }
    // iOS 26 section order (sim 13/14/15_place_ggbridge_expanded*): About, Ratings & Guides, Good to Know, (Featured in
    // Guides), Also at This Location, Hours, Details, ... LiveTune.iosSectionOrder=false keeps the old order.
    if (LiveTune.iosSectionOrder) {
        val rank = listOf("about", "ratings", "reviews", "goodToKnow", "actions", "guides", "airport", "alsoHere", "hours", "details", "bottomButtons", "source")
        out.sortBy { (k, _) -> rank.indexOf(k).let { if (it < 0) rank.size else it } }
    }
    return out
}

@Composable
internal fun ApplePlaceSections(place: Place, onDirections: () -> Unit = {}) {
    // Side margin = applemaps-consumer-nav's 20dp platter inset (its grey #F2F2F2 card bg was NOT copied, user 2026-12-01).
    Column(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp), verticalArrangement = Arrangement.spacedBy(PlaceSheetTune.sectionGapDp.dp)) {
        applePlaceSectionList(place, onDirections).forEach { (_, content) -> content() }
    }
}

// Dark mode (user 2026-12-04): text/muted/lines/tiles follow MapsAppearance.night like the card panel does.
private val PlatterText get() = if (MapsAppearance.night) Color.White else Color(0xFF1D1D1F)
private val PlatterMuted get() = MapsAppearance.secondary
private val PlatterLink = Color(0xFF007AFF)
private val PlatterLine get() = MapsAppearance.divider
private val PlatterCircle get() = MapsAppearance.foreground.copy(alpha = 0.08f)
// Review / rating / chip tiles: the only boxed elements left in the iOS 26 card (user screenshots 2026-12-04).
// Section tiles (ratings box, review/also-here tiles, guides): solid white in light mode like the iOS 26 sim screens
// 13/14_place_ggbridge (user 2026-12-05 "white bg for them"); LiveTune.platterTileAlpha (old look = 0.7).
private val PlatterTile get() = if (MapsAppearance.night) Color.White.copy(alpha = 0.08f) else Color.White.copy(alpha = LiveTune.platterTileAlpha)

private fun platterBody(size: Float = LiveTune.platterBodySize, color: Color = PlatterText) =
    TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color)

@Composable
private fun PlatterTitle(title: String) {
    BasicText(title, Modifier.padding(top = 10.dp, bottom = 2.dp), style = TextStyle(fontFamily = MapsTypography.family,
        fontSize = LiveTune.platterTitleSize.sp, fontWeight = FontWeight.SemiBold, color = PlatterText))
}

@Composable
private fun Platter(content: @Composable ColumnScope.() -> Unit) {
    if (!LiveTune.platterBoxes) { Column(Modifier.fillMaxWidth(), content = content); return }
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(LiveTune.platterCorner.dp))
        .background(PlatterTile).padding(LiveTune.platterPad.dp), content = content)
}

@Composable
private fun PlatterDivider(thickness: Float = 1f) {
    Box(Modifier.fillMaxWidth().height(thickness.dp).background(PlatterLine))
}

@Composable
private fun Glyph(icon: Int, size: Float, tint: Color, modifier: Modifier = Modifier) {
    Image(painterResource(icon), null, modifier.size(size.dp), colorFilter = ColorFilter.tint(tint))
}


/** ratingsBox — iOS "Ratings" white rounded box: one row per category ("Overall", "Customer Service", …), each a 20sp
 * title over a grey thumbs-up glyph + "82%" (17sp semibold) + grey " · 551 ratings", thin grey lines between rows.
 * Look copied from applemaps-consumer-nav PlaceCard.RatingRow (user 2026-12-01 screenshot + "do whatever consumer-nav does").
 * Data: Apple COMPONENT_TYPE_RATING APPLE_RATING values. Verification: compile only; on-device look unverified. */
@Composable
private fun RatingsBox(rows: List<RatingCategory>) {
    Column {
        SheetTitle("Ratings")
        SheetBox {
            rows.forEachIndexed { i, r ->
                if (i > 0) PlatterDivider()
                Column(Modifier.fillMaxWidth().padding(vertical = LiveTune.ratingRowPadV.dp)) {
                    BasicText(r.title, style = platterBody(LiveTune.ratingTitleSize))
                    Spacer(Modifier.height(6.dp))
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Glyph(R.drawable.ic_hand_thumbsup_fill, 16f, PlatterMuted)
                        Spacer(Modifier.width(6.dp))
                        BasicText("${(r.score * 100).roundToInt()}%", style = platterBody(17f).copy(fontWeight = FontWeight.SemiBold))
                        r.count?.let { BasicText(" · $it ratings", style = platterBody(17f, PlatterMuted)) }
                    }
                }
            }
        }
    }
}

/** Small https image (reviewer avatar, rating-source logo): IO download, process LRU cache, failure logged to DiagLog, empty box while loading. */
private object RemoteImages { val cache = android.util.LruCache<String, androidx.compose.ui.graphics.ImageBitmap>(48) }

@Composable
internal fun RemoteImage(url: String, modifier: Modifier, scale: ContentScale) {
    val img by produceState(RemoteImages.cache.get(url), url) {
        if (value != null) return@produceState
        value = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
            runCatching {
                (java.net.URL(url).openConnection() as java.net.HttpURLConnection).run {
                    connectTimeout = 10_000; readTimeout = 10_000
                    inputStream.use { android.graphics.BitmapFactory.decodeStream(it) }
                }?.asImageBitmap()
            }.onFailure { DiagLog.post("place image failed ${it.javaClass.simpleName} host=${java.net.URI(url).host}") }.getOrNull()
        }?.also { RemoteImages.cache.put(url, it) }
    }
    img?.let { Image(it, null, modifier, contentScale = scale) } ?: Box(modifier)
}

private fun airportIcon(label: String): Int = when (label.lowercase()) {
    "bag claims" -> R.drawable.ic_bag_fill
    "food", "drinks" -> R.drawable.ic_fork_knife
    "shops" -> R.drawable.ic_bag
    "restrooms" -> R.drawable.ic_restroomsfamilyrestroom
    else -> R.drawable.ic_building_2_fill
}

/** One round icon of the iOS airport grid: glyph (white mask cut from the iOS 26 sim, drawable-xxhdpi 118 px = circle)
 *  and the circle's top->bottom colours measured on simrc-3001. Unknown labels get no icon. */
internal class AirportCatStyle(val glyph: Int, val top: Color, val bottom: Color)

private val AirportBlue = Color(0xFF5DABFE) to Color(0xFF1B61E3)
private val AirportOrange = Color(0xFFFEA31F) to Color(0xFFE55A15)

internal fun airportCatStyle(label: String): AirportCatStyle? = when (label.lowercase().replace("-", "").replace(" ", "")) {
    "terminals" -> AirportCatStyle(R.drawable.ic_airport_cat_terminals, AirportBlue.first, AirportBlue.second)
    "checkins" -> AirportCatStyle(R.drawable.ic_airport_cat_checkins, AirportBlue.first, AirportBlue.second)
    "gates" -> AirportCatStyle(R.drawable.ic_airport_cat_gates, AirportOrange.first, AirportOrange.second)
    "bagclaims" -> AirportCatStyle(R.drawable.ic_airport_cat_bagclaims, AirportBlue.first, AirportBlue.second)
    "food" -> AirportCatStyle(R.drawable.ic_airport_cat_food, AirportOrange.first, AirportOrange.second)
    "drinks" -> AirportCatStyle(R.drawable.ic_airport_cat_drinks, AirportOrange.first, AirportOrange.second)
    "shops" -> AirportCatStyle(R.drawable.ic_airport_cat_shops, Color(0xFFFDDF25), Color(0xFFEF8E01))
    "restrooms" -> AirportCatStyle(R.drawable.ic_airport_cat_restrooms, Color(0xFFC88DF9), Color(0xFF854BC3))
    else -> null
}

/** AirportCategoryGrid — the iOS airport card's round category icons (sim simrc-2949/3001/5012): 4 per row, a 40 dp circle
 *  shaded top->bottom (blue Terminals/Check-ins/Bag Claims, orange Gates/Food/Drinks, yellow Shops, purple Restrooms) with
 *  a white glyph, label underneath. Shown right under Accepts/Distance and above the photos (IosChrome item "airportGrid").
 *  Data: Apple BROWSE_CATEGORIES (ApplePlaceClient.parseAirportDetails), in Apple's order; unknown labels are skipped.
 *  Tap (interim): runs the category's search like the old chips did and logs "airport grid tap"; iOS opens a
 *  "<Category> at JFK" sheet with a venue-scoped list (next piece, data route still being researched in REA).
 *  Tuning: LiveTune.airportGrid* . Verification: compile only; on-device look not yet seen. */
@Composable
internal fun AirportCategoryGrid(d: AirportDetails) {
    val items = d.browseCategories.mapNotNull { c -> airportCatStyle(c.label)?.let { c to it } }
    if (items.isEmpty()) return
    // With LiveTune.airportSheet the tap opens AirportCategorySheet ("<Category> at JFK") instead of the interim search.
    var openCat by remember(d) { mutableStateOf<com.example.applemaps.map.AirportBrowseCategory?>(null) }
    // back from a place opened out of a list: reopen that list (AirportCategoryReturn)
    LaunchedEffect(d, AirportCategoryReturn.reopen) {
        AirportCategoryReturn.reopen?.let { c -> d.browseCategories.firstOrNull { it.label == c.label }?.let { openCat = it; AirportCategoryReturn.reopen = null } }
    }
    // hand the chosen list to MainScreen's AirportSheetHost (non-modal sheet above the card, not inside it)
    LaunchedEffect(openCat) { openCat?.let { c -> AirportSheetHost.request = d to c; openCat = null } }
    Column(Modifier.fillMaxWidth().padding(horizontal = LiveTune.airportGridSidePadDp.dp)) {
        items.chunked(4).forEach { row ->
            Row(Modifier.fillMaxWidth().height(LiveTune.airportGridRowPitchDp.dp)) {
                row.forEach { (c, s) ->
                    Column(Modifier.weight(1f).clickable { DiagLog.post("airport grid tap ${c.label} sheet=${LiveTune.airportSheet}")
                        if (LiveTune.airportSheet) openCat = c else PlaceSearch.search(c.query) },
                        horizontalAlignment = Alignment.CenterHorizontally) {
                        // airportCategoryCircle — round gradient badge with the white category glyph
                        Box(Modifier.size(LiveTune.airportGridCircleDp.dp).clip(CircleShape)
                            .background(Brush.verticalGradient(listOf(s.top, s.bottom)))) {
                            Image(painterResource(s.glyph), null, Modifier.fillMaxSize())
                        }
                        Spacer(Modifier.height(LiveTune.airportGridLabelGapDp.dp))
                        BasicText(c.label, style = platterBody(LiveTune.airportGridLabelSize), maxLines = 1)
                    }
                }
                repeat(4 - row.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

/** Original Airport Directory: title with code, category chips, Terminals / Airlines / Venue Information panels. */
@Composable
private fun AirportDirectory(d: AirportDetails) {
    var airlinesExpanded by remember(d) { mutableStateOf(false) }
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        PlatterTitle(listOfNotNull("Airport Directory", d.code).joinToString(" · "))
        if (d.browseCategories.isNotEmpty()) Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            d.browseCategories.forEach { c ->
                Row(Modifier.clip(RoundedCornerShape(14.dp)).background(PlatterTile).clickable { PlaceSearch.search(c.query) }
                    .padding(horizontal = 14.dp, vertical = 11.dp), verticalAlignment = Alignment.CenterVertically) {
                    Glyph(airportIcon(c.label), 18f, PlatterLink)
                    Spacer(Modifier.width(8.dp))
                    BasicText(c.label, style = platterBody(15f).copy(fontWeight = FontWeight.SemiBold))
                }
            }
        }
        if (d.terminals.isNotEmpty()) Column {
            PlatterTitle("Terminals")
            Platter {
                d.terminals.forEachIndexed { i, t ->
                    if (i > 0) PlatterDivider(0.5f)
                    Column(Modifier.padding(vertical = 8.dp)) {
                        BasicText(t.name, style = platterBody().copy(fontWeight = FontWeight.SemiBold))
                        if (t.levels.isNotEmpty()) BasicText(t.levels.joinToString(" · "), style = platterBody(14f, PlatterMuted).copy(lineHeight = 18.sp))
                    }
                }
            }
        }
        if (d.airlines.isNotEmpty()) Column {
            PlatterTitle("Airlines")
            Platter {
                (if (airlinesExpanded) d.airlines else d.airlines.take(5)).forEach { BasicText(it, Modifier.padding(vertical = 5.dp), style = platterBody()) }
                if (d.airlines.size > 5) BasicText(if (airlinesExpanded) "Less" else "More",
                    Modifier.clickable { airlinesExpanded = !airlinesExpanded }.padding(top = 8.dp), style = platterBody(color = PlatterLink))
            }
        }
        if (d.accessPoints.isNotEmpty() || d.elevationMeters != null) Column {
            PlatterTitle("Venue Information")
            Platter {
                val walking = d.accessPoints.count(PlaceAccessPoint::walking)
                val driving = d.accessPoints.count(PlaceAccessPoint::driving)
                if (walking > 0) BasicText("$walking walking entrances", Modifier.padding(vertical = 4.dp), style = platterBody())
                if (driving > 0) BasicText("$driving driving entrances", Modifier.padding(vertical = 4.dp), style = platterBody())
                d.elevationMeters?.let { BasicText(String.format(java.util.Locale.US, "Elevation · %.1f m", it), Modifier.padding(vertical = 4.dp), style = platterBody()) }
            }
        }
    }
}

/** Original bottom line: small grey "Google Maps · source · source" (links blue), plus the Apple Maps place link. */
@Composable
private fun SourceLine(place: Place) {
    val uri = LocalUriHandler.current
    val parts = buildList {
        if (place.ratingSource == "Google") add("Google Maps" to null)
        place.dataAttributions.forEach { add(it.text to it.uri) }
        add("Apple Maps place information" to "https://maps.apple.com/place?coordinate=${place.lat},${place.lon}")
    }
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 10.dp)) {
        parts.forEachIndexed { i, (text, url) ->
            if (i > 0) BasicText(" · ", style = platterBody(12f, PlatterMuted))
            val link = url?.takeIf { it.startsWith("https://") || it.startsWith("http://") }
            BasicText(text, if (link == null) Modifier else Modifier.clickable { runCatching { uri.openUri(link) } },
                style = platterBody(12f, if (link == null) PlatterMuted else PlatterLink))
        }
    }
}

@Composable
private fun Credit(text: String, url: String?, modifier: Modifier = Modifier, size: Float = 14f, linkColor: Color = ChromeGlass.blue) {
    val uri = LocalUriHandler.current
    val context = LocalContext.current
    val allowed = url?.takeIf { it.startsWith("https://") || it.startsWith("http://") }
    BasicText(text, modifier.fillMaxWidth().then(if (allowed == null) Modifier else Modifier.clickable {
        try { uri.openUri(allowed) } catch (_: android.content.ActivityNotFoundException) {
            android.widget.Toast.makeText(context, "No app can open this link", android.widget.Toast.LENGTH_SHORT).show()
        }
    }).padding(vertical = 6.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp,
        color = if (allowed == null) ChromeGlass.gray else linkColor))
}
