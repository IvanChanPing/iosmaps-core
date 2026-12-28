package com.iosmaps.rea

import com.iosmaps.core.R
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.layout
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.applemaps.map.Place
import com.example.applemaps.map.PlaceActionKind
import com.example.applemaps.map.PlaceAmenity
import com.example.applemaps.map.PlaceGuide
import com.example.applemaps.map.RelatedPlace
import com.example.applemaps.map.Review
import kotlin.math.roundToInt

/**
 * PlaceSheet: the place card's sections with the sizes of the real iPhone card. The numbers come from the element lists of the
 * iOS 26 simulator captures 11_place_tartine and 15_place_ggbridge (2026-12-05), 1 pt = 1 dp. The same file is used by iOS Maps
 * Core, the Google Maps version and the web map version; what differs per app (sheetNight, sheetPanel, SheetImage, relatedBadge,
 * openRelated) sits at the top of ApplePlaceCard.kt. A section without data is not shown.
 */
internal object PlaceSheetTune {
    var sideMarginDp = 20f       // texts start at x = 20; the caller pads each section by this
    var tileEdgeDp = 16f         // tiles, photos and buttons start at x = 16
    var tileGapDp = 10f
    var tileCornerDp = 26f
    var sectionGapDp = 20f
    var panelLight = 0xFFF2F2F7  // card background behind the white tiles
    var opinionWidthDp = 307f    // rating, review and guide quote tiles
    var opinionHeightDp = 166f
    var vendorWidthDp = 150f     // "yelp 3.8 (63)" tile
    var guideWidthDp = 192f
    var guideHeightDp = 244f
    var relatedWidthDp = 180f
    var relatedHeightDp = 136.3f
    var amenityGapDp = 8f
    var amenityRows = 7          // rows before MORE when Apple sends no number
    var rowPadDp = 15f           // above and below one Hours / Details row (50.3 pt high)
    var buttonHeightDp = 52f
    var buttonGapDp = 8f
}

private val SheetText get() = if (sheetNight) Color.White else Color.Black
private val SheetMuted get() = if (sheetNight) Color(0xFF98989F) else Color(0xFF85858B)
private val SheetLine get() = SheetText.copy(alpha = 0.12f)
private val SheetTileColor get() = if (sheetNight) Color.White.copy(alpha = 0.08f) else Color.White
private val SheetButtonColor get() = if (sheetNight) Color(0xFF0088FF).copy(alpha = 0.2f) else Color(0xFFDFEAF8)
private val SheetBlue = Color(0xFF0088FF)
private val SheetGreen = Color(0xFF34C759)
private val SheetRed = Color(0xFFFF3B30)
private val SheetOrange = Color(0xFFFF7A00)
private val SheetStar = Color(0xFFF5A623)

private fun sheetText(size: Float = 17f, color: Color = SheetText, weight: FontWeight = FontWeight.Normal) =
    TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color, fontWeight = weight, letterSpacing = sheetTracking(size).sp)

/** iOS sets its text tighter than the bare font. Measured against the iPhone card captures of 2026-12-05 (same words, same size). */
private fun sheetTracking(size: Float): Float = when (size) {
    20f -> -0.75f
    17f -> -0.43f
    16f -> -0.4f
    15f -> -0.23f
    14f, 13f -> -0.1f
    else -> 0f
}

/** The round place badge at [sizeDp]. The picture has a wide clear edge for its shadow: 34 of its pixels are the circle itself. */
@Composable
private fun RelatedBadge(p: RelatedPlace, sizeDp: Float) {
    val art = painterResource(relatedBadge(p))
    val k = sizeDp / 32f // the white ring stays outside, as on iPhone
    Box(Modifier.size(sizeDp.dp).clip(CircleShape), contentAlignment = Alignment.Center) {
        Image(art, null, Modifier.requiredSize((art.intrinsicSize.width * k).dp, (art.intrinsicSize.height * k).dp))
    }
}

/** Lets a sideways row run from edge to edge of the card although its section is padded by sideMarginDp. */
internal fun Modifier.sheetBleed(): Modifier = layout { measurable, constraints ->
    val edge = PlaceSheetTune.sideMarginDp.dp.roundToPx()
    val wide = constraints.maxWidth + 2 * edge
    val placeable = measurable.measure(constraints.copy(minWidth = wide, maxWidth = wide))
    layout(constraints.maxWidth, placeable.height) { placeable.place(-edge, 0) }
}

@Composable
private fun SheetGlyph(icon: Int, tint: Color, modifier: Modifier) =
    Image(painterResource(icon), null, modifier, contentScale = ContentScale.Fit, colorFilter = ColorFilter.tint(tint))

/** Section title, 20 pt semibold in a 34 pt high header. Hours and Details bring their own space below ([bottomDp] = 0). */
@Composable
internal fun SheetTitle(title: String, bottomDp: Float = 10f, action: String? = null, onAction: () -> Unit = {}) {
    Row(Modifier.fillMaxWidth().padding(top = 10.dp, bottom = bottomDp.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(title, Modifier.weight(1f), style = sheetText(20f, weight = FontWeight.SemiBold))
        if (action != null) BasicText(action, Modifier.clickable(role = Role.Button, onClick = onAction).padding(start = 12.dp), style = sheetText(15f, SheetBlue))
    }
}

@Composable
private fun SheetTileRow(content: LazyListScope.() -> Unit) = LazyRow(
    Modifier.sheetBleed(), contentPadding = PaddingValues(horizontal = PlaceSheetTune.tileEdgeDp.dp),
    horizontalArrangement = Arrangement.spacedBy(PlaceSheetTune.tileGapDp.dp), content = content)

@Composable
private fun SheetTile(widthDp: Float, heightDp: Float, onClick: (() -> Unit)? = null, content: @Composable ColumnScope.() -> Unit) = Column(
    Modifier.size(widthDp.dp, heightDp.dp).clip(RoundedCornerShape(PlaceSheetTune.tileCornerDp.dp)).background(SheetTileColor)
        .then(if (onClick == null) Modifier else Modifier.clickable(role = Role.Button, onClick = onClick)).padding(16.dp), content = content)

/** White rounded box over the full tile width (list of several ratings). */
@Composable
internal fun SheetBox(content: @Composable ColumnScope.() -> Unit) = Column(
    Modifier.fillMaxWidth().clip(RoundedCornerShape(PlaceSheetTune.tileCornerDp.dp)).background(SheetTileColor).padding(horizontal = 16.dp, vertical = 4.dp),
    content = content)

private fun openLink(uri: androidx.compose.ui.platform.UriHandler, url: String, what: String) {
    DiagLog.post("place open $what")
    runCatching { uri.openUri(url) }.onFailure { DiagLog.post("place open $what failed: ${it.javaClass.simpleName}") }
}

/** About: five lines with MORE at the end of the fifth, then "More on <source>". */
@Composable
internal fun SheetAbout(text: String, sourceName: String?, sourceUrl: String?) {
    val uri = LocalUriHandler.current
    var expanded by remember(text) { mutableStateOf(false) }
    var cut by remember(text) { mutableStateOf(false) }
    Column {
        SheetTitle("About")
        Box(Modifier.fillMaxWidth().then(if (cut && !expanded) Modifier.clickable { expanded = true } else Modifier)) {
            BasicText(text, style = sheetText().copy(lineHeight = 22.sp), maxLines = if (expanded) Int.MAX_VALUE else 5, overflow = TextOverflow.Ellipsis,
                onTextLayout = { if (!expanded) cut = it.hasVisualOverflow })
            if (cut && !expanded) BasicText("MORE", Modifier.align(Alignment.BottomEnd)
                .background(Brush.horizontalGradient(0f to sheetPanel.copy(alpha = 0f), 0.35f to sheetPanel)).padding(start = 34.dp),
                style = sheetText(15f, weight = FontWeight.SemiBold).copy(lineHeight = 22.sp))
        }
        if (sourceName != null) {
            val link = sourceUrl?.takeIf { it.startsWith("https://") || it.startsWith("http://") }
            BasicText(buildAnnotatedString {
                append("More on "); withStyle(SpanStyle(color = if (link != null) SheetBlue else SheetMuted, fontWeight = FontWeight.Medium)) { append(sourceName) }
            }, Modifier.padding(top = 2.dp).then(if (link == null) Modifier else Modifier.clickable { openLink(uri, link, "about source") }), style = sheetText(15f, SheetMuted))
        }
    }
}

/** The drawing for an amenity: Apple's symbol name when it sent one, else a guess from the text, else a check mark. */
private fun amenityIcon(a: PlaceAmenity): Int {
    a.symbolName?.let { name -> AmenityIcons[name.lowercase().filter(Char::isLetterOrDigit)] ?: null.also { DiagLog.post("place amenity symbol unknown: $name") } }?.let { return it }
    val n = a.name.lowercase()
    return when {
        "reservation" in n -> R.drawable.gtk_reservations
        "apple pay" in n -> R.drawable.gtk_applepay
        "contactless" in n -> R.drawable.gtk_nfccontactlesspayment
        "wheelchair" in n || "accessible" in n -> R.drawable.gtk_accessiblewheelchair
        "parking" in n -> R.drawable.gtk_parkingsigncirclefill
        "kids" in n || "famil" in n -> R.drawable.gtk_kidfriendly
        "restroom" in n -> R.drawable.gtk_restroomgenderneutral
        "credit" in n || "card" in n -> R.drawable.gtk_creditcardfill
        "cash" in n -> R.drawable.gtk_cashonly
        "wi-fi" in n || "wifi" in n -> R.drawable.gtk_wifi
        "pet" in n || "dog" in n -> R.drawable.gtk_petswelcome
        else -> R.drawable.gtk_checkmark
    }
}

/** Good to Know: 24 pt icon column, text at +34 pt, a row every 28.3 pt; [visible] rows (Apple's expandThreshold), then MORE. */
@Composable
internal fun SheetAmenities(items: List<PlaceAmenity>, visible: Int?) {
    var all by remember(items) { mutableStateOf(false) }
    val first = (visible?.takeIf { it > 0 } ?: PlaceSheetTune.amenityRows).coerceAtMost(items.size)
    Column {
        SheetTitle("Good to Know")
        Column(verticalArrangement = Arrangement.spacedBy(PlaceSheetTune.amenityGapDp.dp)) {
            items.take(if (all) items.size else first).forEach { a ->
                Row(verticalAlignment = Alignment.CenterVertically) {
                    SheetGlyph(remember(a) { amenityIcon(a) }, SheetText, Modifier.size(24.dp, 16.7.dp))
                    Spacer(Modifier.width(10.dp))
                    BasicText(a.name, style = sheetText())
                }
            }
            if (!all && first < items.size) BasicText("MORE", Modifier.clickable(role = Role.Button) { all = true }.padding(top = 3.dp),
                style = sheetText(15f, weight = FontWeight.SemiBold))
        }
    }
}

internal class SheetAction(val icon: Int, val label: String, val url: String)

internal fun sheetActions(place: Place, orderOnTop: Boolean): List<SheetAction> =
    listOfNotNull(place.menuUrl?.let { SheetAction(R.drawable.ic_menucard_fill, "Menu", it) }) +
        place.placeActions.filter { !(orderOnTop && it.kind == PlaceActionKind.ORDER) }.map {
            when (it.kind) {
                PlaceActionKind.RESERVE -> SheetAction(R.drawable.ic_calendar_badge_clock, "Reserve", it.url)
                PlaceActionKind.TICKETS -> SheetAction(R.drawable.ic_ticket_fill, "Tickets", it.url)
                PlaceActionKind.ORDER -> SheetAction(R.drawable.ic_takeoutbag_and_cup_and_straw_fill, "Order", it.url)
                PlaceActionKind.SHOWTIMES -> SheetAction(R.drawable.ic_ticket_fill, "Showtimes", it.url)
            }
        }

/** Menu / Reserve / Tickets / Showtimes as the same light blue buttons as Call and Website. */
@Composable
internal fun SheetActions(actions: List<SheetAction>) {
    val uri = LocalUriHandler.current
    Row(Modifier.sheetBleed().padding(horizontal = PlaceSheetTune.tileEdgeDp.dp), horizontalArrangement = Arrangement.spacedBy(PlaceSheetTune.buttonGapDp.dp)) {
        actions.forEach { a ->
            Column(Modifier.weight(1f).height(53.dp).clip(RoundedCornerShape(20.dp)).background(SheetButtonColor)
                .clickable(role = Role.Button) { openLink(uri, a.url, a.label) },
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                SheetGlyph(a.icon, SheetBlue, Modifier.size(24.dp, 18.dp))
                Spacer(Modifier.height(4.dp))
                BasicText(a.label, style = sheetText(13f, SheetBlue, FontWeight.SemiBold), maxLines = 1)
            }
        }
    }
}

@Composable
private fun StarRow(value: Double, size: Float) =
    BasicText((0 until 5).joinToString("") { if (value >= it + 0.5) "★" else "☆" }, style = TextStyle(color = SheetStar, fontSize = size.sp))

private fun showsVendor(p: Place) = p.ratingCategories.isEmpty() && p.rating != null && (p.ratingCount ?: 0) > 0
private fun quotes(p: Place) = p.guides.filter { !it.quote.isNullOrBlank() }
internal fun sheetHasOpinions(p: Place) = p.ratingCategories.size == 1 || showsVendor(p) || p.reviews.isNotEmpty() || quotes(p).isNotEmpty()

/** One sideways row: Apple's overall rating or the vendor's stars, then reviews, then what guides say about the place. */
@Composable
internal fun SheetOpinions(place: Place) {
    val uri = LocalUriHandler.current
    val vendor = showsVendor(place); val said = remember(place) { quotes(place) }
    val rated = vendor || place.ratingCategories.isNotEmpty()
    val source = place.ratingSource; val link = place.ratingSourceUrl
    Column {
        SheetTitle(when {
            place.reviews.isNotEmpty() -> if (rated && place.ratingCategories.size <= 1) "Ratings & Reviews" else "Reviews"
            said.isEmpty() -> "Ratings"
            else -> "Ratings & Guides"
        }, action = if (source != null && link != null && (vendor || place.reviews.isNotEmpty())) "Open $source" else null) { link?.let { openLink(uri, it, "rating source") } }
        SheetTileRow {
            if (place.ratingCategories.size == 1) item { AppleRatingTile(place) }
            if (vendor) item { VendorRatingTile(place) }
            items(place.reviews.size) { ReviewTile(place.reviews[it]) }
            items(said.size) { QuoteTile(said[it]) }
        }
    }
}

@Composable
private fun AppleRatingTile(place: Place) = SheetTile(PlaceSheetTune.opinionWidthDp, PlaceSheetTune.opinionHeightDp) {
    val r = place.ratingCategories.first()
    Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) { BasicText(r.title, style = sheetText(weight = FontWeight.Medium)) }
    Row(verticalAlignment = Alignment.CenterVertically) {
        SheetGlyph(R.drawable.sheet_thumbsup, SheetMuted, Modifier.size(13.dp))
        BasicText(buildAnnotatedString {
            withStyle(SpanStyle(fontWeight = FontWeight.SemiBold)) { append(" ${(r.score * 100).roundToInt()}%") }
            r.count?.let { append(" · $it ${if (it == 1) "Rating" else "Ratings"}") }
        }, style = sheetText(color = SheetMuted))
    }
}

@Composable
private fun VendorRatingTile(place: Place) = SheetTile(PlaceSheetTune.vendorWidthDp, PlaceSheetTune.opinionHeightDp) {
    val stars = (place.rating ?: 0.0).let { if (it <= 1.0) it * 5 else it }
    val logo = place.ratingLogoUrl
    if (logo != null) SheetImage(logo, Modifier.height(20.dp).widthIn(max = 90.dp), ContentScale.Fit)
    else BasicText(place.ratingSource ?: "Ratings", style = sheetText(15f, SheetMuted, FontWeight.SemiBold))
    Spacer(Modifier.weight(1f))
    StarRow(stars, 16f)
    Row(verticalAlignment = Alignment.Bottom) {
        BasicText(String.format(java.util.Locale.US, "%.1f", stars), style = sheetText(26f, weight = FontWeight.SemiBold))
        BasicText(" (${place.ratingCount})", Modifier.padding(bottom = 4.dp), style = sheetText(13f, SheetMuted))
    }
}

@Composable
private fun ReviewTile(review: Review) {
    val uri = LocalUriHandler.current
    val link = (review.url ?: review.authorUri)?.takeIf { it.startsWith("https://") || it.startsWith("http://") }
    SheetTile(PlaceSheetTune.opinionWidthDp, PlaceSheetTune.opinionHeightDp, link?.let { l -> { openLink(uri, l, "review") } }) {
        BasicText(review.text, Modifier.weight(1f), style = sheetText().copy(lineHeight = 22.sp), maxLines = 4, overflow = TextOverflow.Ellipsis)
        Spacer(Modifier.height(8.dp))
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(32.dp).clip(CircleShape).background(SheetText.copy(alpha = 0.08f)), contentAlignment = Alignment.Center) {
                val face = review.avatarUrl
                if (face != null) SheetImage(face, Modifier.matchParentSize(), ContentScale.Crop)
                else BasicText(review.author.take(1).uppercase(), style = sheetText(14f, SheetMuted, FontWeight.SemiBold))
            }
            Spacer(Modifier.width(8.dp))
            Column(Modifier.weight(1f)) {
                review.rating?.let { StarRow(it.toDouble(), 12f) }
                BasicText(listOfNotNull(review.author.ifBlank { null }, review.relativePublishTime).joinToString(" · "), style = sheetText(13f, SheetMuted),
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

@Composable
private fun QuoteTile(guide: PlaceGuide) {
    val uri = LocalUriHandler.current
    SheetTile(PlaceSheetTune.opinionWidthDp, PlaceSheetTune.opinionHeightDp, guide.url?.let { u -> { openLink(uri, u, "guide quote") } }) {
        BasicText(guide.quote.orEmpty(), Modifier.weight(1f), style = sheetText().copy(lineHeight = 22.sp), maxLines = 4, overflow = TextOverflow.Ellipsis)
        Spacer(Modifier.height(8.dp))
        Row(verticalAlignment = Alignment.CenterVertically) {
            guide.photoUrl?.let { SheetImage(it, Modifier.size(36.dp).clip(RoundedCornerShape(6.dp)), ContentScale.Crop); Spacer(Modifier.width(8.dp)) }
            Column(Modifier.weight(1f)) {
                BasicText(guide.title, style = sheetText(15f, weight = FontWeight.SemiBold), maxLines = 1, overflow = TextOverflow.Ellipsis)
                BasicText(listOfNotNull(guide.publisher, guide.placeCount?.let { if (it == 1) "1 place" else "$it places" }).joinToString(" · "),
                    style = sheetText(13f, SheetMuted), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

/** Featured in Guides: 192 x 244 pt cover pictures with publisher and title at the bottom. A guide without an address of its own is not tappable. */
@Composable
internal fun SheetGuides(guides: List<PlaceGuide>) {
    val uri = LocalUriHandler.current
    Column {
        SheetTitle("Featured in Guides")
        SheetTileRow {
            items(guides.size) { i ->
                val g = guides[i]
                Box(Modifier.size(PlaceSheetTune.guideWidthDp.dp, PlaceSheetTune.guideHeightDp.dp).clip(RoundedCornerShape(PlaceSheetTune.tileCornerDp.dp))
                    .background(Color(0xFF8E8E93)).then(g.url?.let { u -> Modifier.clickable(role = Role.Button) { openLink(uri, u, "guide") } } ?: Modifier)) {
                    g.photoUrl?.let { SheetImage(it, Modifier.matchParentSize(), ContentScale.Crop) }
                    Box(Modifier.matchParentSize().background(Brush.verticalGradient(0.45f to Color.Transparent, 1f to Color.Black.copy(alpha = 0.65f))))
                    Column(Modifier.align(Alignment.BottomStart).padding(12.dp)) {
                        g.publisher?.let { BasicText(it, style = sheetText(15f, Color.White, FontWeight.Bold), maxLines = 1, overflow = TextOverflow.Ellipsis) }
                        Spacer(Modifier.height(2.dp))
                        BasicText(g.title, style = sheetText(17f, Color.White, FontWeight.SemiBold), maxLines = 3, overflow = TextOverflow.Ellipsis)
                    }
                }
            }
        }
    }
}

/** Also at This Location: 180 x 136 pt tiles with the place's own map icon, name and rating. More = the full list. */
@Composable
internal fun SheetRelated(places: List<RelatedPlace>) {
    var list by remember(places) { mutableStateOf(false) }
    Column {
        SheetTitle("Also at This Location", action = if (places.size > 2) (if (list) "Less" else "More") else null) { list = !list }
        if (list) SheetBox {
            places.forEachIndexed { i, p ->
                if (i > 0) Box(Modifier.fillMaxWidth().height(0.5.dp).background(SheetLine))
                Row(Modifier.fillMaxWidth().clickable(role = Role.Button) { openRelated(p) }.padding(vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                    RelatedBadge(p, 28f); Spacer(Modifier.width(10.dp))
                    Column(Modifier.weight(1f)) { BasicText(p.name, style = sheetText(weight = FontWeight.Medium)); RelatedRating(p, oneLine = true) }
                    SheetGlyph(R.drawable.ic_chevron_forward_semibold, SheetMuted, Modifier.size(13.dp))
                }
            }
        } else SheetTileRow {
            items(places.size) { i ->
                val p = places[i]
                SheetTile(PlaceSheetTune.relatedWidthDp, PlaceSheetTune.relatedHeightDp, { openRelated(p) }) {
                    RelatedBadge(p, 24f)
                    Spacer(Modifier.height(6.dp))
                    BasicText(p.name, style = sheetText(16f, weight = FontWeight.SemiBold), maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Spacer(Modifier.weight(1f))
                    RelatedRating(p, oneLine = false)
                }
            }
        }
    }
}

@Composable
private fun RelatedRating(p: RelatedPlace, oneLine: Boolean) {
    val score = p.rating ?: return
    val max = p.ratingMaximum?.takeIf { it > 0 } ?: return
    val count = p.ratingCount?.let { " ($it)" }.orEmpty()
    if (max > 5.0) Row(verticalAlignment = Alignment.CenterVertically) {
        SheetGlyph(R.drawable.sheet_thumbsup, SheetText, Modifier.size(11.dp))
        BasicText(buildAnnotatedString { withStyle(SpanStyle(color = SheetText, fontWeight = FontWeight.SemiBold)) { append(" ${(score / max * 100).roundToInt()}%") }; append(count) },
            style = sheetText(13f, SheetMuted))
    } else {
        if (!oneLine) p.ratingSource?.let { BasicText(it, style = sheetText(13f, SheetMuted), maxLines = 1) }
        BasicText(buildAnnotatedString {
            if (oneLine) p.ratingSource?.let { append("$it ") }
            withStyle(SpanStyle(color = SheetOrange, fontWeight = FontWeight.SemiBold)) { append(String.format(java.util.Locale.US, "★ %.1f", score)) }; append(count)
        }, style = sheetText(13f, SheetMuted), maxLines = 1)
    }
}

private val AmPm = Regex("\\b(AM|PM)\\b")
private fun hoursText(text: String) = buildAnnotatedString {
    val lines = text.replace(", ", "\n")
    var last = 0
    for (m in AmPm.findAll(lines)) {
        append(lines.substring(last, m.range.first)); withStyle(SpanStyle(fontSize = 14.sp)) { append(m.value) }; last = m.range.last + 1
    }
    append(lines.substring(last))
}

private const val ALL_DAY = "Open 24 hours"

/** Hours: state left and today's hours right, a line, then Normal Hours. Seven equal days are one "Every Day" row, as on iPhone. */
@Composable
internal fun SheetHours(place: Place) {
    val days = remember(place) { place.weeklyHours.map { it.substringBefore(": ") to it.substringAfter(": ", "") } }
    val same = days.size == 7 && days.map { it.second }.distinct().size == 1
    var open by remember(place.name, days) { mutableStateOf(!same) }
    Column {
        SheetTitle("Hours", bottomDp = 0f)
        val allDay = place.hours == ALL_DAY && place.open != false
        if (place.open != null || place.hours != null) Row(Modifier.fillMaxWidth().padding(vertical = PlaceSheetTune.rowPadDp.dp)) {
            place.open?.let { BasicText(if (allDay) ALL_DAY else if (it) "Open" else "Closed", style = sheetText(color = if (it) SheetGreen else SheetRed)) }
            if (!allDay || place.open == null) place.hours?.let { BasicText(remember(it) { hoursText(it) }, Modifier.weight(1f), style = sheetText().copy(textAlign = TextAlign.End)) }
        }
        if (days.isNotEmpty()) {
            Box(Modifier.fillMaxWidth().height(0.5.dp).background(SheetLine))
            Row(Modifier.fillMaxWidth().clickable(role = Role.Button) { open = !open }.padding(top = PlaceSheetTune.rowPadDp.dp), verticalAlignment = Alignment.CenterVertically) {
                BasicText("Normal Hours", Modifier.weight(1f), style = sheetText(color = SheetMuted))
                SheetGlyph(R.drawable.ic_chevron_down, SheetMuted, Modifier.size(15.dp).rotate(if (open) 180f else 0f))
            }
            (if (open) days else if (same) listOf("Every Day" to days[0].second) else emptyList()).forEach { (day, hours) ->
                Row(Modifier.fillMaxWidth().padding(vertical = 2.dp)) {
                    BasicText(day, style = sheetText(), maxLines = 1, softWrap = false)
                    BasicText(remember(hours) { hoursText(hours) }, Modifier.weight(1f), style = sheetText().copy(textAlign = TextAlign.End))
                }
            }
        }
    }
}

/** Details: Phone, Website and Address, grey name left and value right. A tap on the address opens Directions. */
@Composable
internal fun SheetDetails(place: Place, onDirections: () -> Unit) {
    val context = LocalContext.current
    fun open(action: String, address: String) = try {
        context.startActivity(android.content.Intent(action, android.net.Uri.parse(address)))
    } catch (_: android.content.ActivityNotFoundException) {
        android.widget.Toast.makeText(context, "No app can open this", android.widget.Toast.LENGTH_SHORT).show()
    }
    val rows = buildList<Triple<String, String, Pair<Boolean, () -> Unit>>> {
        place.phone?.let { p -> add(Triple("Phone", p, true to { open(android.content.Intent.ACTION_DIAL, "tel:" + p.filter { it.isDigit() || it == '+' }) })) }
        place.website?.let { w ->
            val url = if (w.startsWith("http")) w else "https://$w"
            add(Triple("Website", url.substringAfter("://").removePrefix("www.").substringBefore("/"), true to { open(android.content.Intent.ACTION_VIEW, url) }))
        }
        val address = place.addressLines.joinToString("\n").ifBlank { place.address }
        if (address.isNotBlank()) add(Triple("Address", address, false to onDirections))
    }
    Column {
        SheetTitle("Details", bottomDp = 0f)
        rows.forEachIndexed { i, (label, value, tap) ->
            if (i > 0) Box(Modifier.fillMaxWidth().height(0.5.dp).background(SheetLine))
            Row(Modifier.fillMaxWidth().clickable(onClick = tap.second).padding(vertical = PlaceSheetTune.rowPadDp.dp)) {
                BasicText(label, style = sheetText(color = SheetMuted), maxLines = 1, softWrap = false)
                Spacer(Modifier.width(8.dp))
                BasicText(value, Modifier.weight(1f), style = sheetText(color = if (tap.first) SheetBlue else SheetText).copy(textAlign = TextAlign.End, lineHeight = 22.sp))
            }
        }
    }
}

/** Pin and Claim This Place, 52 pt high. Report an Issue is left out: Apple's form is inside the iPhone app, there is no address to open. */
@Composable
internal fun SheetBottomButtons(place: Place, showClaim: Boolean) {
    val context = LocalContext.current
    val uri = LocalUriHandler.current
    val result = PlaceSearch.selectedPlace
    val claim = showClaim && place.phone != null   // Apple's data has no "is a business" mark; a phone number stands for it
    if (result == null && !claim) return
    Column(Modifier.sheetBleed().padding(horizontal = PlaceSheetTune.tileEdgeDp.dp), verticalArrangement = Arrangement.spacedBy(PlaceSheetTune.buttonGapDp.dp)) {
        if (result != null) {
            val pinned = FavouritePlaces.contains(result.id)
            WideButton(R.drawable.sheet_pin, if (pinned) "Unpin" else "Pin") { FavouritePlaces.toggle(context, result); DiagLog.post("place pin -> ${!pinned}") }
        }
        if (claim) WideButton(R.drawable.sheet_claim, "Claim This Place") { openLink(uri, "https://businessconnect.apple.com/", "claim") }
    }
}

@Composable
private fun WideButton(icon: Int, label: String, onClick: () -> Unit) {
    Box(Modifier.fillMaxWidth().height(PlaceSheetTune.buttonHeightDp.dp).clip(CircleShape).background(SheetButtonColor).clickable(role = Role.Button, onClick = onClick)) {
        SheetGlyph(icon, SheetBlue, Modifier.align(Alignment.CenterStart).padding(start = 20.dp).size(23.dp))
        BasicText(label, Modifier.align(Alignment.Center), style = sheetText(color = SheetBlue, weight = FontWeight.SemiBold))
    }
}

/** Dark label at a photo's lower right corner naming where it comes from (iOS PhotoTileVendorBadge: 20 pt high, 14 pt from the right, 12 pt from the bottom). */
@Composable
internal fun BoxScope.PhotoSourceBadge(source: String?) {
    if (source.isNullOrBlank()) return
    Box(Modifier.align(Alignment.BottomEnd).padding(end = 14.dp, bottom = 12.dp).height(20.dp).clip(CircleShape).background(Color.Black.copy(alpha = 0.55f)).padding(horizontal = 6.dp),
        contentAlignment = Alignment.Center) { BasicText(source, style = sheetText(11f, Color.White.copy(alpha = 0.8f), FontWeight.Medium), maxLines = 1) }
}
