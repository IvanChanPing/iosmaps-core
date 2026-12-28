package com.iosmaps.rea

import android.content.Context
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Work
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.rememberVectorPainter
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject
import android.content.Intent
import android.widget.Toast
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.outlined.IosShare
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler

/**
 * Purpose: persist Home/Work and own the resting Places row's single pending location choice.
 * Invocation: unset Home/Work, Change, or Add calls beginChoosing; PlaceSearch.select calls onSelected.
 * Contract: UI-thread state; Home/Work keep their existing JSON keys and survive restarts. Add uses FavouritePlaces,
 * guarded by ID so an already pinned choice is never toggled off. Starting/closing a search invalidates old requests;
 * clearing/editing its text keeps the choice armed. Replacements leave the old slot intact until selection succeeds.
 * Only the application Context is retained; writes use the existing asynchronous SharedPreferences.apply pattern.
 * Visual: Home/Work show Add or the saved name/address; set slots offer Change/Remove on long-press.
 * Verification: source and parser checks; keyboard, disk/restart and on-device interaction require a later build.
 */
internal object HomeWorkPlaces {
    private const val PREFS = "com.iosmaps.rea.homework"
    private var appContext: Context? = null
    var home by mutableStateOf<PlaceResult?>(null); private set
    var work by mutableStateOf<PlaceResult?>(null); private set
    var assigning by mutableStateOf<String?>(null); private set
    /** PlaceSetupSheet sets this while its own iOS "Details" step owns Home/Work picks: capture() hands the place to the
     * sheet (pending) instead of saving it and opening a card behind the sheet. Add keeps the direct save. */
    var capturing by mutableStateOf(false)
    var pending by mutableStateOf<PlaceResult?>(null)

    /** Called first by PlaceSearch.select; true = the pick went to the open Details step (nothing else may run). */
    fun capture(place: PlaceResult): Boolean {
        val slot = assigning ?: return false
        if (!capturing || slot == "add") return false
        pending = place
        DiagLog.post("places $slot: picked -> details")
        return true
    }

    fun load(context: Context) {
        appContext = context.applicationContext
        val p = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        home = p.getString("home", null)?.let(::parse); work = p.getString("work", null)?.let(::parse)
        DiagLog.post("places home loaded -> ${home?.name ?: "unset"}; work -> ${work?.name ?: "unset"}")
    }

    /** One pending choice for all search entry points; clear old replies before arming its destination. */
    fun beginChoosing(slot: String) {
        require(slot == "home" || slot == "work" || slot == "add")
        cancelChoosing()
        PlaceSearch.clear()
        assigning = slot
        DiagLog.post("places $slot: choose start")
    }

    /** Explicit search Close/Back abandons only the pending choice, never the existing saved place. */
    fun cancelChoosing() {
        val slot = assigning ?: return
        assigning = null
        DiagLog.post("places $slot: choose cancelled")
    }

    /** Consume exactly one resolved PlaceResult; the startup-loaded context also covers direct tile/map picks. */
    fun onSelected(context: Context?, place: PlaceResult) {
        val slot = assigning ?: return
        val ctx = context ?: appContext ?: run { DiagLog.post("places $slot: save unavailable (no context)"); return }
        if (slot == "add") {
            if (!FavouritePlaces.contains(place.id)) FavouritePlaces.toggle(ctx, place)
            assigning = null
            DiagLog.post("places add -> ${place.name}")
            return
        }
        assigning = null
        save(ctx, slot, place)
    }

    /** Store one Home/Work place (same JSON keys as before); used by onSelected and the Details step's Done. */
    fun save(context: Context, slot: String, place: PlaceResult) {
        require(slot == "home" || slot == "work")
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(slot, JSONObject().put("id", place.id).put("name", place.name)
            .put("address", place.address).put("type", place.type).put("lat", place.lat).put("lon", place.lon).toString()).apply()
        if (slot == "home") home = place else work = place
        DiagLog.post("places $slot set -> ${place.name}")
    }

    /** Remove only the named Home/Work preference; unrelated pinned membership stays unchanged. */
    fun remove(context: Context, slot: String) {
        require(slot == "home" || slot == "work")
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().remove(slot).apply()
        if (slot == "home") home = null else work = null
        DiagLog.post("places $slot removed")
    }

    private fun parse(s: String): PlaceResult? = runCatching {
        val o = JSONObject(s)
        PlaceResult(o.getString("id"), o.getString("name"), o.optString("address").ifEmpty { null }, o.optString("type").ifEmpty { null }, o.getDouble("lat"), o.getDouble("lon"))
    }.getOrNull()
}

/** The saved place for a Home/Work slot (null = unset). */
private fun slotPlace(slot: String): PlaceResult? = if (slot == "home") HomeWorkPlaces.home else HomeWorkPlaces.work

private val TileFill get() = Color(LiveTune.placeTileFillArgb) // pale blue circle (by eye from sim 02_main)
private val TileBlue get() = Color(LiveTune.placeTileBlueArgb)

/** Purpose/Invocation: resting-sheet Places row; unset Home/Work and Add arm the existing search picker.
 * Contract: opening a saved tile uses openPlace; one-shot selection is owned by HomeWorkPlaces. Long-press on a
 * set slot reuses CollectionDialog/CollectionAction; cancelling Change preserves its existing saved place.
 * Visual: round blue Home/Work tiles, saved-name subtitles, favourite tiles and Add; geometry/colors use LiveTune.
 * Verification: source/parser checks only; tap, long-press, keyboard and restart UI acceptance pending. */
@Composable
internal fun PlacesRow(onSearchFocused: () -> Unit, title: @Composable () -> Unit) {
    val context = LocalContext.current
    var editingSlot by remember { mutableStateOf<String?>(null) }
    // iOS: unset Home/Work and Add open their own "Set up …"/"Add Pin" sheet (PlaceSetupSheet), not the main search.
    var setupSlot by remember { mutableStateOf<String?>(null) }
    var setupInitial by remember { mutableStateOf<PlaceResult?>(null) } // non-null = long-press "Edit Details"
    fun arm(slot: String) { setupInitial = null; setupSlot = slot }
    fun open(place: PlaceResult) { HomeWorkPlaces.cancelChoosing(); PlaceSearch.openPlace(place) }
    // iOS: a saved Home tile opens Directions My Location -> Home (simrc-2022); Work assumed the same (not captured).
    fun directions(place: PlaceResult) { HomeWorkPlaces.cancelChoosing(); Directions.open(place) }
    fun subtitle(place: PlaceResult?) = place?.name?.takeIf { it.isNotBlank() }
        ?: place?.address?.substringBefore(',')?.takeIf { it.isNotBlank() } ?: "Add"
    title()
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp),
        horizontalArrangement = Arrangement.spacedBy(LiveTune.placeTileGapDp.dp)) {
        // iOS (simrc-2021/2030): unset slots come first (Work "Add" before a saved Home); a saved slot is a cyan (Home) /
        // brown (Work, colour from the Details glyph — saved Work tile not captured) circle with a white glyph and a grey
        // drive-time subtitle ("12 min", PlaceEta; falls back to the name until the time arrives).
        val from = PlaceSearch.userProvider()
        // Prefetch the focused-search "Suggested Places" (+ photos) while the resting sheet shows, so tapping the search
        // bar finds them ready. Phone recording 2026-12-06: loaded only after the tap, the cards popped in at +0.4 s
        // (pushing Recents down, one dropped frame) and their photos at +0.6/+0.73 s. load() is cached 10 min / 1 km.
        LaunchedEffect(from != null) { if (from != null) SuggestedPlacesStore.load() }
        listOf("home", "work").sortedBy { if (slotPlace(it) == null) 0 else 1 }.forEach { slot ->
            val saved = slotPlace(slot)
            val label = if (slot == "home") "Home" else "Work"
            if (saved != null && from != null) LaunchedEffect(saved.id) { PlaceEta.request(saved, from) }
            val eta = saved?.let { PlaceEta.seconds[it.id] }?.let { "${(it + 59) / 60} min" }
            androidx.compose.runtime.key(slot) {
                if (saved == null) Tile(vector = if (slot == "home") Icons.Filled.Home else Icons.Filled.Work, label = label, sub = "Add") { arm(slot) }
                else Tile(glyph = slot, label = label, sub = eta ?: subtitle(saved), subGrey = true, onLongClick = { editingSlot = slot }) {
                    DiagLog.post("places $slot: directions -> ${saved.name}"); directions(saved)
                }
            }
        }
        FavouritePlaces.items.forEach { p ->
            androidx.compose.runtime.key(p.id) { Tile(badge = placeGlyph(p.type, p.poiType), label = p.name, sub = null) { open(p) } }
        }
        Tile(vector = Icons.Filled.Add, label = "Add", sub = null) { arm("add") }
    }
    setupSlot?.let { slot -> androidx.compose.runtime.key(slot, setupInitial?.id) { PlaceSetupSheet(slot, setupInitial) { setupSlot = null; setupInitial = null } } }
    // iOS long-press menu on a saved tile (simrc-2016/2025): "Edit Details" (opens the Details step) and red "Unpin".
    // Drawn with the existing CollectionDialog (blue text), not the iOS context-menu look.
    editingSlot?.let { slot ->
        val label = if (slot == "home") "Home" else "Work"
        CollectionDialog(label, { editingSlot = null }) {
            CollectionAction("Edit Details") { editingSlot = null; setupInitial = slotPlace(slot); setupSlot = slot }
            CollectionAction("Unpin") { HomeWorkPlaces.remove(context, slot); editingSlot = null }
            CollectionAction("Cancel") { editingSlot = null }
        }
    }
}

/** Purpose/Visual: one round Places tile with a single-line name and optional blue saved-place subtitle.
 * Invocation: PlacesRow; native combinedClickable shares tap/long-press with accessibility.
 * Contract: optional long-press only for set Home/Work; existing callbacks own storage/navigation.
 * Verification: parser/source review; rendered sizing and gesture acceptance await an authorized build. */
@OptIn(androidx.compose.foundation.ExperimentalFoundationApi::class)
@Composable
private fun Tile(vector: ImageVector? = null, badge: Int? = null, glyph: String? = null, label: String, sub: String?, subGrey: Boolean = false,
                 onLongClick: (() -> Unit)? = null, onClick: () -> Unit) {
    val d = LiveTune.placeTileDp
    Column(Modifier.width(d.dp).combinedClickable(role = Role.Button, onClick = onClick,
        onLongClickLabel = if (onLongClick != null) "Edit Details or unpin $label" else null, onLongClick = onLongClick), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(d.dp).clip(CircleShape).background(TileFill), contentAlignment = Alignment.Center) {
            if (glyph != null) HomeWorkGlyphCircle(glyph, d) // savedHomeWorkTile — full cyan/brown circle, white glyph
            else if (vector != null) Image(rememberVectorPainter(vector), label, Modifier.size((d * LiveTune.placeTileIconScale).dp), colorFilter = ColorFilter.tint(TileBlue))
            else if (badge != null) Image(painterResource(badge), label, Modifier.size((d * LiveTune.placeTileBadgeScale).dp))
        }
        BasicText(label, Modifier.padding(top = LiveTune.placeTileLabelGapDp.dp), maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = TextStyle(fontFamily = MapsTypography.family, fontSize = LiveTune.placeTileTextSp.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.foreground, textAlign = TextAlign.Center))
        if (sub != null) BasicText(sub, maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = TextStyle(fontFamily = MapsTypography.family, fontSize = LiveTune.placeTileTextSp.sp, color = if (subGrey) Verified_secondaryGray else TileBlue, textAlign = TextAlign.Center))
    }
}

/**
 * iosGridButton — iOS "GridButton" row (sim 2026-12-05, iPhone 17 Pro light 003_B_weather_open_scroll2 tree + pixels:
 * 370x52 pt at x=16, 10 pt gap on the resting sheet / 8 pt on the place card, fill sampled #DFEAF8, blue title centred,
 * icon ~22 pt from the left edge). Used by the resting-sheet footer and the place-card bottom buttons.
 * Sizes are LiveTune hooks (gridButtonHeightDp, gridButtonIconDp). Dark fill is a guess (blue 20 %), not captured.
 */
@Composable
internal fun IosGridButton(icon: ImageVector, label: String, onClick: () -> Unit) {
    val blue = Color(0xFF0088FF)
    val fill = if (MapsAppearance.night) blue.copy(alpha = 0.2f) else Color(0xFFDFEAF8)
    Box(Modifier.fillMaxWidth().height(LiveTune.gridButtonHeightDp.dp).clip(RoundedCornerShape(50))
        .background(fill).clickable(role = Role.Button, onClick = onClick)) {
        Image(rememberVectorPainter(icon), contentDescription = null, colorFilter = ColorFilter.tint(blue),
            modifier = Modifier.align(Alignment.CenterStart).padding(start = 20.dp).size(LiveTune.gridButtonIconDp.dp))
        BasicText(label, Modifier.align(Alignment.Center), style = TextStyle(fontFamily = MapsTypography.family,
            fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = blue))
    }
}

/**
 * restingFooter — bottom of the resting sheet dragged up (sim 003_B_weather_open_scroll2): Share My Location /
 * Mark My Location / Report an Issue rows, then grey "Terms & Conditions ›". Only Share My Location is wired:
 * Mark My Location (drops a "Marked Location" pin + card) and Report an Issue (Apple report form) have no backend yet
 * and are left out rather than shown dead. Share = Android share sheet with a maps.apple.com ll= link of the last fix
 * (PlaceSearch.userProvider pair = latitude, longitude, as PlaceEta uses it).
 * Logs: "share my location" / "share my location: no fix", "terms open".
 */
@Composable
internal fun RestingFooter() {
    val ctx = LocalContext.current
    val uri = LocalUriHandler.current
    Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp).padding(top = 38.dp, bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        IosGridButton(Icons.Outlined.IosShare, "Share My Location") {
            val loc = PlaceSearch.userProvider()
            if (loc == null) {
                DiagLog.post("share my location: no fix")
                Toast.makeText(ctx, "Your location isn't available yet", Toast.LENGTH_SHORT).show()
            } else {
                DiagLog.post("share my location")
                val link = "https://maps.apple.com/?ll=%.6f,%.6f".format(java.util.Locale.US, loc.first, loc.second)
                ctx.startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, link), null))
            }
        }
        // Purpose/Invocation: Mark My Location immediately opens the retained pin/card from the current fix.
        // Contract: PlaceSearch owns replacement and off-main geocoding; no fix leaves the existing mark intact.
        // Visual: existing blue footer row; missing fix gets a clear toast. Verification: source/PSI, no device run.
        if (LiveTune.markMyLocation) IosGridButton(Icons.Outlined.PushPin, "Mark My Location") {
            val loc = PlaceSearch.userProvider()
            if (loc == null) {
                DiagLog.post("mark: no fix")
                Toast.makeText(ctx, "Your location isn't available yet", Toast.LENGTH_SHORT).show()
            } else {
                PlaceSearch.markLocation(ctx, loc.first, loc.second)
            }
        }
        BasicText("Terms & Conditions \u203a", Modifier.padding(top = 6.dp).clickable(role = Role.Button) {
            DiagLog.post("terms open"); runCatching { uri.openUri("https://www.apple.com/legal/internet-services/maps/terms-en.html") }
        }, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 12.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.secondary))
    }
}
