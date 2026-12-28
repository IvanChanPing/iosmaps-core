package com.iosmaps.rea

import com.iosmaps.core.R

import android.view.WindowManager
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.DisposableEffect
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.viewinterop.AndroidView
import com.iosmaps.rea.coremap.CoreMap as GoogleMap
import com.iosmaps.rea.coremap.CameraPosition
import com.iosmaps.rea.coremap.LatLng
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

/**
 * PlaceSetupSheet — iOS "Set up Home" / "Set up Work" / "Add Pin" sheet, opened by the Places row tiles.
 *
 * What it looks like (iOS sim 2026-12-06, simrc-2004/2031/2033 + native-home-open frames 105-107, spec
 * docs/HOME_WORK_ADD_SPEC.md): a light grey (#F1F0F5) full-height sheet with large rounded corners rises from the
 * bottom over the dimmed map; centred bold title; round blue "Done" check button (43 pt, #0C8DF5) on the title row;
 * white pill search field "Apple Maps" with magnifier + mic (clear-x while typing); grey "Siri Suggestions" header;
 * the keyboard comes up after the sheet. Typed text shows the shared search rows (SearchResultsList).
 * Motion: recorded rise reached 63 % at +0.213 s and was full by +0.85 s (a 0.64 s recording gap hides the exact
 * curve), so the tween below is an approximation — LiveTune.placeSetupOpenMs / placeSetupCloseMs / placeSetupDimAlpha.
 *
 * Behaviour: opening arms HomeWorkPlaces for the slot; picking a row saves through the existing
 * PlaceSearch.select -> HomeWorkPlaces.onSelected path, then the sheet closes and clears the search it made.
 * Done (or Back) with nothing picked just closes, as iOS does (Work 2032, Add 2034).
 * Not yet ported: the iOS "Details" step after a pick (Label/Address/Type), Add's "Nearby Transit" suggestion.
 * Logs (DiagLog): "places setup <slot> open", "places setup <slot> close <why>".
 * Status: source only, not compiled or run.
 */
private val SetupEnterEase = CubicBezierEasing(0.25f, 0.1f, 0.25f, 1f)
private val SetupExitEase = CubicBezierEasing(0.4f, 0f, 1f, 1f)

@Composable
internal fun PlaceSetupSheet(slot: String, initial: PlaceResult? = null, onDismiss: () -> Unit) {
    val scope = rememberCoroutineScope()
    val sheet = remember { Animatable(0f) } // 0 = below the screen, 1 = in place
    var closing by remember { mutableStateOf(false) }
    var query by remember { mutableStateOf("") }
    val ctx = LocalContext.current
    var details by remember { mutableStateOf(initial) } // iOS "Details" step: the picked place, or Edit Details' saved one
    var type by remember { mutableStateOf(slot) }        // Details Type rows: "home" | "work" | "pin" (the place's category)
    var refining by remember { mutableStateOf(false) }   // iOS "Refine Home Location" map page
    val focus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    val close: (String) -> Unit = { why ->
        if (!closing) {
            closing = true
            DiagLog.post("places setup $slot close $why")
            keyboard?.hide()
            scope.launch { sheet.animateTo(0f, tween(LiveTune.placeSetupCloseMs, easing = SetupExitEase)); onDismiss() }
        }
    }
    val cancel: () -> Unit = { HomeWorkPlaces.cancelChoosing(); if (initial == null) PlaceSearch.clear(); close("done") }
    // Details Done: save by the chosen Type. Home/Work replace that slot (an edited slot moved to the other type is
    // removed); the category row pins the place like Add does.
    val commit: () -> Unit = {
        details?.let { p ->
            if (type == "home" || type == "work") HomeWorkPlaces.save(ctx, type, p)
            else if (!FavouritePlaces.contains(p.id)) FavouritePlaces.toggle(ctx, p)
            if (initial != null && type != slot && (slot == "home" || slot == "work")) HomeWorkPlaces.remove(ctx, slot)
            DiagLog.post("places setup $slot details done type=$type")
        }
        HomeWorkPlaces.cancelChoosing(); if (initial == null) PlaceSearch.clear(); close("details done")
    }
    DisposableEffect(Unit) { onDispose { HomeWorkPlaces.capturing = false; HomeWorkPlaces.pending = null } }
    LaunchedEffect(Unit) {
        if (initial == null) {
            HomeWorkPlaces.beginChoosing(slot)
            HomeWorkPlaces.capturing = slot != "add" // Home/Work picks go to the Details step (PlaceSearch.select -> capture)
            // Add: a pick saves directly (HomeWorkPlaces.onSelected clears assigning) -> close and drop what it opened behind us.
            launch { snapshotFlow { HomeWorkPlaces.assigning }.first { it == null }; if (!closing) { PlaceSearch.clear(); close("saved") } }
            launch { snapshotFlow { HomeWorkPlaces.pending }.collect { p -> if (p != null) { details = p; type = slot; HomeWorkPlaces.pending = null; keyboard?.hide() } } }
        }
        DiagLog.post("places setup $slot open edit=${initial != null}")
        sheet.animateTo(1f, tween(LiveTune.placeSetupOpenMs, easing = SetupEnterEase))
        if (initial == null) runCatching { focus.requestFocus(); keyboard?.show() }.onFailure { DiagLog.post("places setup focus failed: ${it.javaClass.simpleName}") }
    }
    val back: () -> Unit = {
        when {
            refining -> refining = false
            details != null && initial == null -> { details = null; DiagLog.post("places setup $slot details back") }
            else -> cancel()
        }
    }
    val night = MapsAppearance.night
    val fill = if (night) Color(0xFF1C1C1E) else Color(0xFFF1F0F5)       // sampled frame-0107 (dark: guess)
    val fieldFill = if (night) Color(0xFF2C2C2E) else Color(0xFFFCFCFE)  // sampled frame-0107 (dark: guess)
    val title = when (slot) { "home" -> "Set up Home"; "work" -> "Set up Work"; else -> "Add Pin" }
    Dialog(onDismissRequest = back, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect { window?.run { setDimAmount(0f); clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND); setWindowAnimations(0) } }
        Box(Modifier.fillMaxSize().drawBehind { drawRect(Color.Black, alpha = (LiveTune.placeSetupDimAlpha * sheet.value).coerceIn(0f, 1f)) }) {
            // setupSheetPanel — grey rounded full-height panel, slides up from the bottom
            Column(Modifier.fillMaxSize().statusBarsPadding().padding(top = LiveTune.placeSetupTopGapDp.dp)
                .graphicsLayer { translationY = (1f - sheet.value) * size.height }
                .clip(RoundedCornerShape(LiveTune.placeSetupCornerDp.dp)).background(fill)
                .clickable(interactionSource = null, indication = null) {}.imePadding()) {
                val d = details
                if (d != null && refining) RefinePage(d, slot, onClose = { refining = false }) { lat, lon ->
                    details = d.copy(lat = lat, lon = lon); refining = false; DiagLog.post("places refine done")
                } else if (d != null) DetailsPage(d, type, editing = initial != null, onType = { type = it },
                    onClose = back, onDone = commit, onRefine = { refining = true; DiagLog.post("places refine open") },
                    onUnpin = { HomeWorkPlaces.remove(ctx, slot); close("unpin") })
                else {
                // setupTitleRow — centred bold title, round blue check "Done" button at the right
                Box(Modifier.fillMaxWidth().height(76.dp)) {
                    BasicText(title, Modifier.align(Alignment.Center), style = TextStyle(fontFamily = MapsTypography.family,
                        fontSize = 21.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
                    Box(Modifier.align(Alignment.CenterEnd).padding(end = 16.dp).size(LiveTune.placeSetupDoneDp.dp).clip(CircleShape)
                        .background(Color(0xFF0C8DF5)).clickable(role = Role.Button, onClickLabel = "Done", onClick = cancel),
                        contentAlignment = Alignment.Center) {
                        Image(painterResource(R.drawable.ic_done_check), "Done", Modifier.size(24.dp), colorFilter = ColorFilter.tint(Color.White))
                    }
                }
                // setupSearchField — white pill "Apple Maps" with magnifier, mic, clear-x while typing
                Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 2.dp).fillMaxWidth().height(44.dp).clip(RoundedCornerShape(50))
                    .background(fieldFill).padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Image(painterResource(R.drawable.sf_magnifyingglass), null, Modifier.size(18.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
                    Spacer(Modifier.width(8.dp))
                    Box(Modifier.weight(1f)) {
                        if (query.isEmpty()) BasicText("Apple Maps", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.secondary))
                        BasicTextField(query, { q -> query = q; PlaceSearch.autocomplete(q) }, Modifier.fillMaxWidth().focusRequester(focus),
                            singleLine = true, cursorBrush = SolidColor(Color(0xFF0C8DF5)),
                            textStyle = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground),
                            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                            keyboardActions = KeyboardActions(onSearch = { if (query.isNotBlank()) PlaceSearch.search(query) }))
                    }
                    if (query.isEmpty()) Image(painterResource(R.drawable.sf_microphone_fill), "Dictate", Modifier.size(18.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
                    else Box(Modifier.size(20.dp).clip(CircleShape).background(MapsAppearance.foreground)
                        .clickable(role = Role.Button, onClickLabel = "Clear text") { query = ""; PlaceSearch.clear() }, // clear() leaves HomeWorkPlaces.assigning armed
                        contentAlignment = Alignment.Center) {
                        Image(painterResource(R.drawable.sf_xmark), "Clear text", Modifier.size(9.dp), colorFilter = ColorFilter.tint(fill))
                    }
                }
                if (query.isEmpty()) BasicText("Siri Suggestions", Modifier.padding(start = 20.dp, top = 40.dp),
                    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 16.sp, fontWeight = FontWeight.SemiBold, color = Verified_secondaryGray))
                else Box(Modifier.padding(top = 16.dp).weight(1f)) { SearchResultsList() }
                }
            }
        }
    }
}

/** homeWorkBrush — iOS Home cyan / Work brown circle fills (sampled simrc-2030 Home tile #30DBF9->#059FB9,
 * simrc-2009 My work glyph #AA8269->#7B5844). Shared by the Details rows, saved tiles and the refine pin. */
internal fun homeWorkBrush(slot: String): Brush = if (slot == "work")
    Brush.verticalGradient(listOf(Color(0xFFAA8269), Color(0xFF7B5844))) else Brush.verticalGradient(listOf(Color(0xFF30DBF9), Color(0xFF059FB9)))

/** homeWorkGlyphCircle — round cyan (Home) / brown (Work) badge with a white house / briefcase. */
@Composable
internal fun HomeWorkGlyphCircle(slot: String, sizeDp: Float) {
    Box(Modifier.size(sizeDp.dp).clip(CircleShape).background(homeWorkBrush(slot)), contentAlignment = Alignment.Center) {
        Image(painterResource(if (slot == "work") R.drawable.ic_work_glyph else R.drawable.ic_home_glyph), null, Modifier.size((sizeDp * 0.56f).dp))
    }
}

/** sheetHeaderRow — iOS sheet header: optional white round X (left), bold centred title, round Done check (right:
 * blue when enabled, grey when not — Refine's Done stays grey until the map is moved, simrc-2028/2044). */
@Composable
private fun SheetHeader(title: String, onClose: (() -> Unit)?, onDone: () -> Unit, doneEnabled: Boolean = true) {
    val d = LiveTune.placeSetupDoneDp.dp
    Box(Modifier.fillMaxWidth().height(76.dp)) {
        if (onClose != null) Box(Modifier.align(Alignment.CenterStart).padding(start = 16.dp).size(d).clip(CircleShape)
            .background(if (MapsAppearance.night) Color(0xFF2C2C2E) else Color.White).clickable(role = Role.Button, onClickLabel = "Close", onClick = onClose),
            contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(16.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
        }
        BasicText(title, Modifier.align(Alignment.Center).padding(horizontal = 70.dp), maxLines = 1, style = TextStyle(fontFamily = MapsTypography.family,
            fontSize = 21.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground, textAlign = TextAlign.Center))
        Box(Modifier.align(Alignment.CenterEnd).padding(end = 16.dp).size(d).clip(CircleShape)
            .background(if (doneEnabled) Color(0xFF0C8DF5) else Color(0xFFC7C7CC))
            .clickable(enabled = doneEnabled, role = Role.Button, onClickLabel = "Done", onClick = onDone), contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.ic_done_check), "Done", Modifier.size(24.dp), colorFilter = ColorFilter.tint(Color.White))
        }
    }
}

private val groupFill @Composable get() = if (MapsAppearance.night) Color(0xFF2C2C2E) else Color.White

@Composable
private fun SectionLabel(text: String) = BasicText(text, Modifier.padding(start = 16.dp, top = 22.dp, bottom = 8.dp),
    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = Verified_secondaryGray))

/** detailsGroup — white rounded group box (iOS inset grouped list). */
@Composable
private fun Group(content: @Composable () -> Unit) =
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(groupFill)) { content() }

@Composable
private fun GroupDivider() = Box(Modifier.padding(start = 16.dp).fillMaxWidth().height(0.5.dp).background(ExtrasProvisional.dividerColor))

/** detailsTypeRow — glyph + text, blue check at the right when selected. */
@Composable
private fun TypeRow(glyph: @Composable () -> Unit, text: String, checked: Boolean, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(52.dp).clickable(role = Role.RadioButton, onClick = onClick).padding(horizontal = 16.dp),
        verticalAlignment = Alignment.CenterVertically) {
        glyph(); Spacer(Modifier.width(12.dp))
        BasicText(text, Modifier.weight(1f), maxLines = 1, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
        if (checked) Image(painterResource(R.drawable.ic_done_check), "Selected", Modifier.size(16.dp), colorFilter = ColorFilter.tint(Color(0xFF0C8DF5)))
    }
}

/**
 * DetailsPage — iOS "Details" step after a Home/Work pick, and "Edit Details" from a saved tile's long-press
 * (simrc-2009/2017): X | Details | Done; Label (glyph + Home/Work/name); Address (grey lines); Type: the place's own
 * category, My home, My work (check on the chosen one). Edit mode adds "Refine Location on the Map" and red "Unpin".
 * Not ported: My school (no school slot in this app) and Create a Contact Card (app has no contacts).
 */
@Composable
private fun DetailsPage(place: PlaceResult, type: String, editing: Boolean, onType: (String) -> Unit, onClose: () -> Unit,
                        onDone: () -> Unit, onRefine: () -> Unit, onUnpin: () -> Unit) {
    val glyph: @Composable (String) -> Unit = { t ->
        if (t == "home" || t == "work") HomeWorkGlyphCircle(t, 30f)
        else Image(painterResource(placeGlyph(place.type, place.poiType)), null, Modifier.size(30.dp))
    }
    val text17 = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground)
    Column(Modifier.fillMaxSize()) {
        SheetHeader("Details", onClose, onDone)
        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 16.dp)) {
            SectionLabel("Label")
            Group {
                Row(Modifier.fillMaxWidth().height(52.dp).padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                    glyph(type); Spacer(Modifier.width(12.dp))
                    BasicText(when (type) { "home" -> "Home"; "work" -> "Work"; else -> place.name }, maxLines = 1, style = text17)
                }
            }
            SectionLabel("Address")
            Group {
                val parts = place.address?.split(", ").orEmpty()
                val lines = if (parts.size >= 3) listOf(parts.first(), parts.subList(1, parts.size - 1).joinToString(", "), parts.last()) else parts
                BasicText(lines.joinToString("\n").ifEmpty { place.name }, Modifier.padding(horizontal = 16.dp, vertical = 14.dp),
                    style = text17.copy(color = Verified_secondaryGray))
            }
            SectionLabel("Type")
            Group {
                if (!place.type.isNullOrBlank()) { TypeRow({ glyph("pin") }, place.type, type == "pin") { onType("pin") }; GroupDivider() }
                TypeRow({ glyph("home") }, "My home", type == "home") { onType("home") }; GroupDivider()
                TypeRow({ glyph("work") }, "My work", type == "work") { onType("work") }
            }
            if (editing) {
                Spacer(Modifier.height(24.dp))
                Group {
                    BasicText("Refine Location on the Map", Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onRefine)
                        .padding(horizontal = 16.dp, vertical = 15.dp), style = text17.copy(color = Color(0xFF0C8DF5)))
                    GroupDivider()
                    BasicText("Unpin", Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onUnpin)
                        .padding(horizontal = 16.dp, vertical = 15.dp), style = text17.copy(color = Color(0xFFFF3B30)))
                }
            }
            Spacer(Modifier.height(32.dp))
        }
    }
}

/**
 * RefinePage — iOS "Refine Home Location" (simrc-2028/2040-2046, native-refine-* frames): X | title | Done (grey until
 * the map is dragged); grey "Pan & zoom map to refine location" bar; a full map with a fixed centre cyan balloon (white
 * ring, white house, tail, dot on the exact point); Explore/Transit/Satellite/Driving segments at the bottom.
 * A plain tap does nothing (observed); a drag moves the map under the pin and enables Done; Done returns the centre.
 * Map (iOS Maps Core port 2026-12-18): STAND-IN. The REA app put a second Google MapView in this dialog; iOS Maps Core
 * draws one Vulkan map in the Activity window, which a Dialog window cannot show. The map area is a grey box saying so;
 * Done stays off (nothing can be dragged). Logs: "places refine moved". Status: compile-only.
 */
@Composable
private fun RefinePage(place: PlaceResult, slot: String, onClose: () -> Unit, onDone: (Double, Double) -> Unit) {
    var moved by remember { mutableStateOf(false) }
    var target by remember { mutableStateOf(place.lat to place.lon) }
    var mode by remember { mutableStateOf(0) }
    val gmap: GoogleMap? = null   // no second map in this dialog (see header)
    Column(Modifier.fillMaxSize()) {
        SheetHeader(if (slot == "work") "Refine Work Location" else "Refine Home Location", onClose, { onDone(target.first, target.second) }, doneEnabled = moved)
        // refineHintBar — grey strip with the instruction text
        BasicText("Pan & zoom map to refine location", Modifier.fillMaxWidth().background(Color(0x14000000)).padding(vertical = 10.dp),
            style = TextStyle(fontFamily = MapsTypography.family, fontSize = 16.sp, color = Verified_secondaryGray, textAlign = TextAlign.Center))
        Box(Modifier.weight(1f).fillMaxWidth()) {
            // refineMapStandIn — grey full-size box with one centred grey line of text (no map in this dialog, see header)
            Box(Modifier.fillMaxSize().background(Color(0xFFE5E5EA)), contentAlignment = Alignment.Center) {
                BasicText("Map refine is not available in iOS Maps Core yet", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = Verified_secondaryGray))
            }
            // refineCentrePin — cyan/brown balloon: white-ringed glyph circle, small white tail, dot on the map centre
            Column(Modifier.align(Alignment.Center).offset(y = (-36).dp), horizontalAlignment = Alignment.CenterHorizontally) {
                Box(Modifier.size(64.dp).clip(CircleShape).background(Color.White), contentAlignment = Alignment.Center) { HomeWorkGlyphCircle(slot, 58f) }
                Box(Modifier.size(width = 4.dp, height = 8.dp).background(Color.White))
                Box(Modifier.size(8.dp).clip(CircleShape).background(Color.White).padding(1.5.dp).clip(CircleShape).background(homeWorkBrush(slot)))
            }
            // refineMapModes — white rounded segmented control: Explore / Transit / Satellite / Driving
            Row(Modifier.align(Alignment.BottomCenter).padding(12.dp).fillMaxWidth().clip(RoundedCornerShape(22.dp)).background(groupFill).padding(4.dp)) {
                listOf("Explore", "Transit", "Satellite", "Driving").forEachIndexed { i, label ->
                    BasicText(label, Modifier.weight(1f).clip(RoundedCornerShape(18.dp))
                        .background(if (i == mode) Color(0x1F000000) else Color.Transparent)
                        .clickable(role = Role.Tab) {
                            mode = i
                            gmap?.apply { mapType = if (i == 2) GoogleMap.MAP_TYPE_HYBRID else GoogleMap.MAP_TYPE_NORMAL; isTrafficEnabled = i == 3 }
                        }.padding(vertical = 9.dp),
                        style = TextStyle(fontFamily = MapsTypography.family, fontSize = 16.sp, fontWeight = if (i == mode) FontWeight.SemiBold else FontWeight.Normal,
                            color = MapsAppearance.foreground, textAlign = TextAlign.Center))
                }
            }
        }
    }
}
