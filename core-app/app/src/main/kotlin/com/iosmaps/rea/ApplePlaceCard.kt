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
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.material.icons.outlined.Verified
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.example.applemaps.map.AirportDetails
import com.example.applemaps.map.Place
import com.example.applemaps.map.PlaceAccessPoint
import com.example.applemaps.map.PlaceActionKind
import com.example.applemaps.map.PlaceAmenity
import com.example.applemaps.map.RatingCategory
import com.example.applemaps.map.RelatedPlace
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

/** Purpose: the rich place sections below the photos, each drawn with the look of the same section in
 * IvanChanPing/applemaps-consumer-nav (user 2026-12-01: keep the new order, make every section resemble the original,
 * add the original's sections that were missing). Invocation: PlaceBody beneath photos; onDirections = card Directions.
 * Contract: same Place data; absent values stay absent. Visual: 24sp bold titles, white r16 platters (pad 20), 14sp grey
 * labels, 17sp body; Details (Hours + Website/Phone/Address), Good to Know icon rows, action buttons, rating summary +
 * review cards, Airport Directory chips/panels, Also at This Location cards, one small source line.
 * iosmaps-rea (2026-12-01): data is iOS (Apple) only; related places open via name search (Apple ids are not Google ids).
 * Verification: compile only; on-device look unverified. */
/** applePlaceSectionList — the same sections, as (key, content) pairs, so the place card can show them in a LazyColumn
 * (Codex lag review 2026-12-05 item 1: trace slice 413978 measured 87 text nodes / 13.5 ms because every section was
 * composed on entry). ApplePlaceSections (eager Column) and IosChrome.placeBodyItems (lazy) both use this list. */
internal fun applePlaceSectionList(place: Place, onDirections: () -> Unit): List<Pair<String, @Composable () -> Unit>> {
    val out = ArrayList<Pair<String, @Composable () -> Unit>>()
    fun add(key: String, content: @Composable () -> Unit) { out += key to content }
    val hasContact = place.website != null || place.phone != null || place.address.isNotBlank()
    val hasHours = place.hours != null || place.weeklyHours.isNotEmpty()
    val hasRating = place.rating != null && (place.ratingCount ?: 0) > 0
    if (hasHours) add("hours") { HoursPlatter(place) }
    if (hasContact) add("details") { Column { PlatterTitle("Details"); ContactPlatter(place, onDirections) } }
    place.description?.let { text -> add("about") { AboutSection(text, place.aboutAttribution) } }
    if (place.ratingCategories.isNotEmpty()) add("ratings") { RatingsBox(place.ratingCategories) }
    val amenities = place.amenityDetails.ifEmpty { place.amenities.map(::PlaceAmenity) }
    if (amenities.isNotEmpty()) add("goodToKnow") { Column {
        PlatterTitle("Good to Know")
        Platter { amenities.forEachIndexed { i, a -> if (i > 0) Spacer(Modifier.height(4.dp)); AmenityRow(a) } }
    } }
    add("actions") { PlaceActionButtons(place) }
    // The Ratings box already shows the overall score, so the summary card is only drawn without it.
    val showSummary = hasRating && place.ratingCategories.isEmpty()
    if (showSummary || place.reviews.isNotEmpty()) add("reviews") { RatingsReviews(place, showSummary) }
    if (!hasRating && place.reviews.isNotEmpty()) place.ratingSource?.let { src -> add("credit") { Credit(src, null) } }
    // With the iOS round-icon grid on (IosChrome, above the photos) the old Directory chips/panels are not shown: iOS has none.
    place.airportDetails?.takeIf { !LiveTune.airportGrid }?.let { a -> add("airport") { AirportDirectory(a) } }
    if (place.relatedPlaces.isNotEmpty()) add("alsoHere") { AlsoAtThisLocation(place.relatedPlaces) }
    add("source") { SourceLine(place) }
    if (LiveTune.placeBottomButtons) add("bottomButtons") { PlaceBottomButtons(place) }
    // iOS 26 section order (sim 13/14/15_place_ggbridge_expanded*): About, Ratings & Guides, Good to Know, (Featured in
    // Guides), Also at This Location, Hours, Details, ... LiveTune.iosSectionOrder=false keeps the old order.
    if (LiveTune.iosSectionOrder) {
        val rank = listOf("about", "ratings", "reviews", "credit", "goodToKnow", "actions", "airport", "alsoHere", "hours", "details", "source", "bottomButtons")
        out.sortBy { (k, _) -> rank.indexOf(k).let { if (it < 0) rank.size else it } }
    }
    return out
}

@Composable
internal fun ApplePlaceSections(place: Place, onDirections: () -> Unit = {}) {
    // Side margin = applemaps-consumer-nav's 20dp platter inset (its grey #F2F2F2 card bg was NOT copied, user 2026-12-01).
    Column(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        applePlaceSectionList(place, onDirections).forEach { (_, content) -> content() }
    }
}

// Dark mode (user 2026-12-04): text/muted/lines/tiles follow MapsAppearance.night like the card panel does.
private val PlatterText get() = if (MapsAppearance.night) Color.White else Color(0xFF1D1D1F)
private val PlatterMuted get() = MapsAppearance.secondary
private val PlatterLink = Color(0xFF007AFF)
private val PlatterOpen = Color(0xFF65C366)
private val PlatterClosed = Color(0xFFE8534E)
private val PlatterLine get() = MapsAppearance.divider
private val PlatterCircle get() = MapsAppearance.foreground.copy(alpha = 0.08f)
// Review / rating / chip tiles: the only boxed elements left in the iOS 26 card (user screenshots 2026-12-04).
// Section tiles (ratings box, review/also-here tiles, guides): solid white in light mode like the iOS 26 sim screens
// 13/14_place_ggbridge (user 2026-12-05 "white bg for them"); LiveTune.platterTileAlpha (old look = 0.7).
private val PlatterTile get() = if (MapsAppearance.night) Color.White.copy(alpha = 0.08f) else Color.White.copy(alpha = LiveTune.platterTileAlpha)
private val PlatterStar = Color(0xFFF5A623)
private val PlatterOrange = Color(0xFFFF9500)

private fun platterBody(size: Float = LiveTune.platterBodySize, color: Color = PlatterText) =
    TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color)

@Composable
private fun PlatterTitle(title: String) {
    BasicText(title, Modifier.padding(top = 10.dp, bottom = 2.dp), style = TextStyle(fontFamily = MapsTypography.family,
        fontSize = LiveTune.platterTitleSize.sp, fontWeight = FontWeight.SemiBold, color = PlatterText))
}

@Composable
private fun PlatterLabel(label: String) {
    BasicText(label, Modifier.padding(bottom = 3.dp), style = platterBody(LiveTune.platterLabelSize, PlatterMuted))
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

/** Compiled once (Codex lag item 4, trace user-20261205-0756: Regex was rebuilt on every composition). */
private val AmPmRegex = Regex("\\b(AM|PM)\\b")

/** "10:30 AM – 8:00 PM" with AM/PM drawn smaller. Callers remember the result by text + live AM/PM size. */
private fun smallAmPm(text: String) = buildAnnotatedString {
    var last = 0
    for (m in AmPmRegex.findAll(text)) {
        append(text.substring(last, m.range.first))
        withStyle(SpanStyle(fontSize = LiveTune.platterAmPmSize.sp)) { append(m.value) }
        last = m.range.last + 1
    }
    append(text.substring(last))
}

/** Original Hours platter (grey label, today's hours, Open/Closed, down-arrow); the arrow folds the weekly list,
 * which starts open so Weekly Hours stays visible. */
@Composable
private fun HoursPlatter(place: Place) {
    var expanded by remember(place.name, place.weeklyHours) { mutableStateOf(true) }
    Column {
        PlatterTitle("Hours")
        Platter {
            Row(Modifier.fillMaxWidth().padding(vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                place.open?.let { BasicText(if (it) "Open" else "Closed", style = platterBody(color = if (it) PlatterOpen else PlatterClosed)) }
                Spacer(Modifier.weight(1f))
                place.hours?.let { val amPmSize = LiveTune.platterAmPmSize; BasicText(remember(it, amPmSize) { smallAmPm(it) }, style = platterBody().copy(textAlign = TextAlign.End)) }
            }
            if (place.weeklyHours.isNotEmpty()) {
                PlatterDivider(0.5f)
                Row(Modifier.fillMaxWidth().clickable { expanded = !expanded }.padding(top = 10.dp, bottom = 4.dp),
                    verticalAlignment = Alignment.CenterVertically) {
                    BasicText("Normal Hours", Modifier.weight(1f), style = platterBody(color = PlatterMuted))
                    Glyph(R.drawable.ic_chevron_down, 14f, PlatterMuted)
                }
                if (expanded) place.weeklyHours.forEach { day ->
                    Row(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                        BasicText(day.substringBefore(": "), Modifier.width(LiveTune.platterDayWidth.dp), style = platterBody())
                        val amPmSize = LiveTune.platterAmPmSize
                        BasicText(remember(day, amPmSize) { smallAmPm(day.substringAfter(": ", day)) }, Modifier.weight(1f),
                            style = platterBody(LiveTune.platterHoursSize).copy(textAlign = TextAlign.End))
                    }
                }
            }
        }
    }
}

/** Original contact platter: Website (host, blue), Phone (blue), Address with a round directions button. */
@Composable
private fun ContactPlatter(place: Place, onDirections: () -> Unit) {
    val context = LocalContext.current
    fun open(intent: android.content.Intent) = try { context.startActivity(intent) } catch (_: android.content.ActivityNotFoundException) {
        android.widget.Toast.makeText(context, "No app can open this", android.widget.Toast.LENGTH_SHORT).show()
    }
    Platter {
        val rows = buildList<@Composable () -> Unit> {
            place.website?.let { w ->
                val url = if (w.startsWith("http")) w else "https://$w"
                add { ContactRow("Website", url.removePrefix("https://").removePrefix("http://").removePrefix("www.").substringBefore("/")) {
                    open(android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.parse(url))) } }
            }
            place.phone?.let { p -> add { ContactRow("Phone", p) {
                open(android.content.Intent(android.content.Intent.ACTION_DIAL, android.net.Uri.parse("tel:" + p.filter { it.isDigit() || it == '+' }))) } } }
            if (place.address.isNotBlank()) add {
                Row(Modifier.fillMaxWidth().padding(vertical = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        BasicText("Address", style = platterBody(LiveTune.platterLabelSize, PlatterMuted))
                        Spacer(Modifier.height(2.dp))
                        BasicText(place.address, style = platterBody())
                    }
                    Spacer(Modifier.width(12.dp))
                    Box(Modifier.size(30.dp).clip(CircleShape).background(PlatterCircle).clickable { onDirections() }, contentAlignment = Alignment.Center) {
                        Glyph(R.drawable.ic_arrow_triangle_turn_up_right_semibold, 14f, PlatterLink)
                    }
                }
            }
        }
        rows.forEachIndexed { i, row -> if (i > 0) PlatterDivider(); row() }
    }
}

@Composable
private fun ContactRow(label: String, value: String, onClick: () -> Unit) {
    Column(Modifier.fillMaxWidth().clickable(onClick = onClick).padding(vertical = 10.dp)) {
        BasicText(label, style = platterBody(LiveTune.platterLabelSize, PlatterMuted))
        Spacer(Modifier.height(2.dp))
        BasicText(value, style = platterBody(color = PlatterLink))
    }
}

@Composable
private fun AboutSection(text: String, attribution: com.example.applemaps.map.PlaceAttribution?) {
    var expanded by remember(text) { mutableStateOf(false) }
    Column {
        PlatterTitle("About")
        Platter {
            BasicText(text, style = platterBody().copy(lineHeight = LiveTune.platterAboutLineHeight.sp),
                maxLines = if (expanded) Int.MAX_VALUE else LiveTune.platterAboutLines, overflow = TextOverflow.Ellipsis)
            if (text.length > 220) {
                BasicText(if (expanded) "Less" else "More", Modifier.padding(top = 8.dp).clickable { expanded = !expanded },
                    style = platterBody(color = PlatterLink))
            }
            attribution?.let { Credit("More on ${it.text}", it.uri, Modifier.padding(top = 6.dp), LiveTune.platterCreditSize, PlatterLink) }
        }
    }
}

private fun amenityIcon(a: PlaceAmenity): Int {
    val n = listOfNotNull(a.name, a.symbolName).joinToString(" ").lowercase()
    return when {
        "reservation" in n -> R.drawable.ic_reservations
        "apple pay" in n -> R.drawable.ic_applepay
        "contactless" in n -> R.drawable.ic_nfccontactlesspayment
        "wheelchair" in n || "accessible" in n -> R.drawable.ic_accessiblewheelchair
        "curbside" in n -> R.drawable.ic_car_fill
        "cash" in n -> R.drawable.ic_cashonly
        "credit" in n || "card" in n -> R.drawable.ic_creditcard_fill
        "wi-fi" in n || "wifi" in n -> R.drawable.ic_wifi
        else -> R.drawable.ic_checkmark
    }
}

@Composable
private fun AmenityRow(a: PlaceAmenity) {
    Row(Modifier.padding(vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Glyph(amenityIcon(a), 22f, PlatterText)
        Spacer(Modifier.width(14.dp))
        BasicText(a.name, style = platterBody())
    }
}

/** Menu / Reserve / Tickets / Order / Showtimes as the original's grey 52dp buttons (blue glyph + 11sp label). */
@Composable
private fun PlaceActionButtons(place: Place) {
    val uri = LocalUriHandler.current
    val items = listOfNotNull(place.menuUrl?.let { Triple(R.drawable.ic_menucard_fill, "Menu", it) }) +
        place.placeActions.filter { !(LiveTune.orderInTopRow && it.kind == PlaceActionKind.ORDER) }.map {
            when (it.kind) {
                PlaceActionKind.RESERVE -> Triple(R.drawable.ic_calendar_badge_clock, "Reserve", it.url)
                PlaceActionKind.TICKETS -> Triple(R.drawable.ic_ticket_fill, "Tickets", it.url)
                PlaceActionKind.ORDER -> Triple(R.drawable.ic_takeoutbag_and_cup_and_straw_fill, "Order", it.url)
                PlaceActionKind.SHOWTIMES -> Triple(R.drawable.ic_ticket_fill, "Showtimes", it.url)
            }
        }
    if (items.isEmpty()) return
    val scroll = items.size > 5
    Row((if (scroll) Modifier.horizontalScroll(rememberScrollState()) else Modifier).fillMaxWidth().padding(top = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        items.forEach { (icon, label, url) ->
            Column((if (scroll) Modifier.width(84.dp) else Modifier.weight(1f)).height(52.dp).clip(RoundedCornerShape(10.dp))
                .background(PlatterTile).clickable { runCatching { uri.openUri(url) } },
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                Glyph(icon, 20f, Color(0xFF0088FA))
                Spacer(Modifier.height(3.dp))
                BasicText(label, style = platterBody(11f, Color(0xFF0088FA)).copy(fontWeight = FontWeight.SemiBold))
            }
        }
    }
}

/** placeBottomButtons — iOS place-card bottom group (sim 2026-12-05 tree MUActionGroupSectionView: Report an Issue /
 * Pin / Claim This Place, 370x52 pt rows, 8 pt gap; landmark cards have no Claim). Wired here: Pin (= our pinned places,
 * FavouritePlaces, same list as the Places row tiles and gold map stars; label "Unpin" once pinned is my choice, iOS
 * label after pinning not captured) and Claim This Place (opens Apple Business Connect, URL checked 200 on 2026-12-05).
 * Report an Issue has no backend -> left out. Claim shows only when the place has a phone number: HEURISTIC for
 * "is a business" (Apple data here has no business flag); LiveTune.claimButton turns it off. Logs "place pin -> .." / "place claim". */
@Composable
private fun PlaceBottomButtons(place: Place) {
    val ctx = LocalContext.current
    val uri = LocalUriHandler.current
    val result = PlaceSearch.selectedPlace
    val showClaim = LiveTune.claimButton && place.phone != null
    if (result == null && !showClaim) return
    Column(Modifier.fillMaxWidth().padding(top = 10.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (result != null) {
            val pinned = FavouritePlaces.contains(result.id)
            IosGridButton(androidx.compose.material.icons.Icons.Outlined.PushPin, if (pinned) "Unpin" else "Pin") {
                FavouritePlaces.toggle(ctx, result); DiagLog.post("place pin -> ${!pinned}")
            }
        }
        if (showClaim) IosGridButton(androidx.compose.material.icons.Icons.Outlined.Verified, "Claim This Place") {
            DiagLog.post("place claim"); runCatching { uri.openUri("https://businessconnect.apple.com/") }
        }
    }
}

/** ratingsBox — iOS "Ratings" white rounded box: one row per category ("Overall", "Customer Service", …), each a 20sp
 * title over a grey thumbs-up glyph + "82%" (17sp semibold) + grey " · 551 ratings", thin grey lines between rows.
 * Look copied from applemaps-consumer-nav PlaceCard.RatingRow (user 2026-12-01 screenshot + "do whatever consumer-nav does").
 * Data: Apple COMPONENT_TYPE_RATING APPLE_RATING values. Verification: compile only; on-device look unverified. */
@Composable
private fun RatingsBox(rows: List<RatingCategory>) {
    Column {
        PlatterTitle("Ratings")
        Platter {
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

@Composable
private fun StarRow(value: Double, size: Float) {
    BasicText((0 until 5).joinToString("") { if (value >= it + 0.5) "★" else "☆" }, style = TextStyle(color = PlatterStar, fontSize = size.sp))
}

/** Original "Ratings & Reviews": rating summary card (source, score, stars, count) then one card per review. */
@Composable
private fun RatingsReviews(place: Place, hasRating: Boolean) {
    val uri = LocalUriHandler.current
    Column {
        // Header + "Open Yelp" (iOS screenshot 2026-12-04; link = rating attribution web URL)
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.weight(1f)) { PlatterTitle(if (hasRating) "Ratings & Reviews" else "Reviews") }
            val src = place.ratingSource; val link = place.ratingSourceUrl
            if (src != null && link != null) BasicText("Open $src", Modifier.padding(top = 10.dp).clickable {
                runCatching { uri.openUri(link) }.onFailure { DiagLog.post("place open rating source failed: ${it.javaClass.simpleName}") } },
                style = platterBody(15f, PlatterLink))
        }
        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            if (hasRating) {
                val rating = place.rating ?: 0.0
                val stars5 = if (rating <= 1.0) rating * 5 else rating
                Column(Modifier.width(150.dp).height(LiveTune.reviewCardHeight.dp).clip(RoundedCornerShape(LiveTune.tileCorner.dp))
                    .background(PlatterTile).padding(16.dp)) {
                    val logo = place.ratingLogoUrl
                    if (logo != null) RemoteImage(logo, Modifier.height(20.dp).widthIn(max = 90.dp), ContentScale.Fit)
                    else BasicText(place.ratingSource ?: "Ratings", style = platterBody(15f, PlatterMuted).copy(fontWeight = FontWeight.SemiBold))
                    Spacer(Modifier.weight(1f))
                    // iOS screenshot: stars above "3.8 (148)"
                    StarRow(stars5, 16f)
                    Spacer(Modifier.height(2.dp))
                    Row(verticalAlignment = Alignment.Bottom) {
                        BasicText(String.format(java.util.Locale.US, "%.1f", stars5), style = platterBody(26f).copy(fontWeight = FontWeight.SemiBold))
                        BasicText(" (${place.ratingCount})", Modifier.padding(bottom = 3.dp), style = platterBody(13f, PlatterMuted))
                    }
                }
            }
            place.reviews.forEach { review ->
                Column(Modifier.width(LiveTune.reviewCardWidth.dp).height(LiveTune.reviewCardHeight.dp)
                    .clip(RoundedCornerShape(LiveTune.tileCorner.dp)).background(PlatterTile)
                    .then(review.url?.let { u -> Modifier.clickable { runCatching { uri.openUri(u) } } } ?: Modifier).padding(16.dp)) {
                    BasicText(review.text, Modifier.weight(1f), style = platterBody(LiveTune.reviewTextSize).copy(lineHeight = 20.sp),
                        maxLines = 4, overflow = TextOverflow.Ellipsis)
                    Spacer(Modifier.height(8.dp))
                    // iOS screenshot: round avatar, stars above grey "Name · Last month"
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        val link = review.authorUri?.takeIf { it.startsWith("https://") || it.startsWith("http://") }
                        Box(Modifier.size(32.dp).clip(CircleShape).background(PlatterCircle), contentAlignment = Alignment.Center) {
                            review.avatarUrl?.let { RemoteImage(it, Modifier.matchParentSize(), ContentScale.Crop) }
                                ?: BasicText(review.author.take(1).uppercase(), style = platterBody(14f, PlatterMuted).copy(fontWeight = FontWeight.SemiBold))
                        }
                        Spacer(Modifier.width(8.dp))
                        Column(Modifier.weight(1f)) {
                            review.rating?.let { StarRow(it.toDouble(), LiveTune.reviewStarSize) }
                            BasicText(listOfNotNull(review.author.ifBlank { null }, review.relativePublishTime).joinToString(" · "),
                                if (link == null) Modifier else Modifier.clickable { runCatching { uri.openUri(link) } },
                                style = platterBody(13f, if (link == null) PlatterMuted else PlatterLink),
                                maxLines = 1, overflow = TextOverflow.Ellipsis)
                        }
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

@Composable
private fun RelatedRating(p: RelatedPlace) {
    val score = p.rating
    val max = p.ratingMaximum
    if (score != null && max != null && max > 0.0) {
        val value = if (max <= 5.0) String.format(java.util.Locale.US, "★ %.1f", score) else "👍 ${(score / max * 100).roundToInt()}%"
        BasicText(listOfNotNull(p.ratingSource, value, p.ratingCount?.let { "($it)" }).joinToString(" · "),
            style = platterBody(13f, if (max <= 5.0) PlatterOrange else PlatterMuted), maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** Original "Also at This Location": sideways cards (first 6); More switches to a full list with chevrons. */
@Composable
private fun AlsoAtThisLocation(places: List<RelatedPlace>) {
    var expanded by remember(places) { mutableStateOf(false) }
    Column {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.weight(1f)) { PlatterTitle("Also at This Location") }
            if (places.size > 6) BasicText(if (expanded) "Less" else "More", Modifier.clickable { expanded = !expanded }.padding(8.dp),
                style = platterBody(color = PlatterLink))
        }
        Spacer(Modifier.height(8.dp))
        if (expanded) {
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(LiveTune.tileCorner.dp)).background(PlatterTile)) {
                places.forEachIndexed { i, p ->
                    Row(Modifier.fillMaxWidth().clickable { PlaceSearch.search(p.name) }.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
                        Box(Modifier.size(36.dp).clip(CircleShape).background(PlatterCircle), contentAlignment = Alignment.Center) {
                            Glyph(R.drawable.ic_mappin_and_ellipse, 18f, PlatterMuted)
                        }
                        Spacer(Modifier.width(12.dp))
                        Column(Modifier.weight(1f)) {
                            BasicText(p.name, style = platterBody().copy(fontWeight = FontWeight.SemiBold))
                            RelatedRating(p)
                        }
                        Glyph(R.drawable.ic_chevron_forward_semibold, 14f, PlatterMuted)
                    }
                    if (i < places.lastIndex) PlatterDivider(0.5f)
                }
            }
        } else {
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                places.take(6).forEach { p ->
                    Column(Modifier.width(150.dp).height(150.dp).clip(RoundedCornerShape(LiveTune.tileCorner.dp)).background(PlatterTile)
                        .clickable { PlaceSearch.search(p.name) }.padding(16.dp)) {
                        Box(Modifier.size(34.dp).clip(CircleShape).background(PlatterCircle), contentAlignment = Alignment.Center) {
                            Glyph(R.drawable.ic_car_fill, 18f, PlatterMuted)
                        }
                        Spacer(Modifier.height(10.dp))
                        BasicText(p.name, style = platterBody(16f).copy(fontWeight = FontWeight.SemiBold), maxLines = 2, overflow = TextOverflow.Ellipsis)
                        Spacer(Modifier.weight(1f))
                        RelatedRating(p)
                    }
                }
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
