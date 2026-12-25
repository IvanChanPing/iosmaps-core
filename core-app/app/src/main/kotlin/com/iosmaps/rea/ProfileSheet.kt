package com.iosmaps.rea

import com.iosmaps.core.R

import android.content.Context
import android.view.WindowManager
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import android.widget.Toast
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentHeight
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.foundation.selection.toggleable
import com.iosmaps.core.MapDisplay
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import kotlinx.coroutines.launch

/**
 * RoutePrefs — iOS Profile > Preferences: default travel mode (Driving / Walking / Transit / Cycling) and the Driving
 * "Avoid" switches. Stored in prefs "route_prefs"; Directions.open() starts with this mode and these avoids (it was
 * always Drive with no avoids). 2026-12-06 (user: 'and the settings', iOS sim frames): full iOS list added.
 * Transit Bus / Subway & Light Rail / Commuter Rail -> Routes API transitPreferences.allowedTravelModes (BUS / SUBWAY+
 * LIGHT_RAIL / TRAIN, docs read 2026-12-06). Walking/Cycling Hills / Busy Roads / Stairs are published through Rust
 * to the native Apple routing preferences. Ferry has no Google TransitTravelMode value.
 */
object RoutePrefs {
    var defaultMode by mutableStateOf(TravelMode.Drive); private set
    var avoidTolls by mutableStateOf(false); private set
    var avoidHighways by mutableStateOf(false); private set
    private fun prefs(c: Context) = c.getSharedPreferences("route_prefs", Context.MODE_PRIVATE)
    // Walking/cycling settings are also published to Rust for the native Apple request writer.
    val flagDefaults = linkedMapOf("walk_hills" to false, "walk_busy" to false, "walk_stairs" to false,
        "cycle_hills" to false, "cycle_busy" to false, "t_bus" to true, "t_subway" to true, "t_rail" to true, "t_ferry" to true)
    private val flags = androidx.compose.runtime.mutableStateMapOf<String, Boolean>()
    fun flag(k: String) = flags[k] ?: flagDefaults[k] ?: false
    fun setFlag(c: Context, k: String, v: Boolean) { flags[k] = v; prefs(c).edit().putBoolean(k, v).apply(); pushAvoids(); DiagLog.post("route prefs $k=$v") }
    /** Existing preference lifecycle -> Rust value mask; no request is started here. Checked with the native schema fields. */
    private fun pushAvoids() = com.iosmaps.core.SmallIssues.avoids(flag("walk_stairs"), flag("walk_hills"), flag("walk_busy"), flag("cycle_hills"), flag("cycle_busy"))
    /** null = all kinds (field omitted). Ferry cannot be expressed in allowedTravelModes. */
    fun transitModes(): List<String>? {
        val bus = flag("t_bus"); val sub = flag("t_subway"); val rail = flag("t_rail")
        if (bus && sub && rail) return null
        return buildList { if (bus) add("BUS"); if (sub) { add("SUBWAY"); add("LIGHT_RAIL") }; if (rail) add("TRAIN") }.ifEmpty { null }
    }
    fun load(c: Context) {
        val p = prefs(c)
        flagDefaults.forEach { (k, d) -> flags[k] = p.getBoolean(k, d) }
        defaultMode = runCatching { TravelMode.valueOf(p.getString("mode", TravelMode.Drive.name)!!) }.getOrDefault(TravelMode.Drive)
        avoidTolls = p.getBoolean("tolls", false); avoidHighways = p.getBoolean("highways", false)
        pushAvoids()
    }
    fun setMode(c: Context, m: TravelMode) { defaultMode = m; prefs(c).edit().putString("mode", m.name).apply(); DiagLog.post("route prefs mode=${m.name}") }
    fun setAvoid(c: Context, tolls: Boolean, highways: Boolean) {
        avoidTolls = tolls; avoidHighways = highways
        prefs(c).edit().putBoolean("tolls", tolls).putBoolean("highways", highways).apply(); DiagLog.post("route prefs avoid tolls=$tolls highways=$highways")
    }
}

private enum class ProfilePage { Main, Places, Reports, Offline, Preferences }

/**
 * ProfileSheet — what the round profile button opens (was a small Appearance dialog). Copies the iOS 26 sim
 * (2026-12-05, iPhone 17 Pro light, 001_C_profile_open + element dump): a floating rounded sheet at the bottom over the
 * dimmed map; grey round X top-right; big grey person avatar (92 pt); bold "Account" (iOS: "Apple Account") and
 * "Sign in to your account ›"; one grouped box of 50 pt rows with a 31 pt coloured circle icon, title, grey value and ›:
 *   Places (purple, count of pinned places) / Reports (red) / Offline Maps (grey, "Download") / Preferences (grey,
 *   default travel mode). Each row opens its page as its own sheet rising over the profile sheet (as on iOS):
 *   - Places: Pinned / Guides counts + the pinned places list (tap -> place card).
 *   - Reports: "No Reports" empty state (iOS also has "Report a New Issue"; no report backend here -> left out).
 *   - Offline Maps: OfflinePage, the areas on the phone "Download New Map" and Apple's settings (OfflineMaps.kt).
 *   - Preferences: Directions default mode + Driving Avoid Tolls / Highways (RoutePrefs), then Appearance
 *     (Night/Day/Auto) and the developer "Search look" switch that used to be the only things in the old menu.
 * Sign in: Google sign-in is planned last (user decision) -> tapping shows a short "not available yet" note.
 * Logs "profile ...". Status: unbuilt, uncompiled.
 */
/** Motion from the iOS 26 sim recording (user frames 2026-12-06, 1000749666/67): the profile sheet rises from below the
 * screen while the map dims (light road 237 -> 191 = black at ~0.2, same in every settled frame); about half way at the
 * first frame, ~90% by the third (decelerating). Each row's page (Preferences etc.) rises as its own full-height sheet
 * over the profile sheet, title + X pinned while the list scrolls. iOS uses a physics sheet; here tween + decelerate easing
 * (no physics). Close / page X = the same motion reversed (iOS close not in the frames -> UNVERIFIED). Hooks:
 * LiveTune.profileOpenMs / profileCloseMs / profilePageMs / profileDimAlpha. Platform dialog dim + window animation are
 * turned off so only this motion shows (logged if the dialog window is not reachable). Unbuilt. */
private val ProfileEnterEase = CubicBezierEasing(0.2f, 0.9f, 0.25f, 1f)
private val ProfileExitEase = CubicBezierEasing(0.4f, 0f, 1f, 1f)

@Composable
internal fun ProfileSheet(onDismiss: () -> Unit) {
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    val sheet = remember { Animatable(0f) }    // 0 = below the screen, 1 = in place
    val pageAnim = remember { Animatable(0f) } // page sheet over the profile sheet
    var page by remember { mutableStateOf<ProfilePage?>(null) }
    var closing by remember { mutableStateOf(false) }
    val close: () -> Unit = {
        if (!closing) {
            closing = true; DiagLog.post("profile close")
            scope.launch { sheet.animateTo(0f, tween(LiveTune.profileCloseMs, easing = ProfileExitEase)); onDismiss() }
        }
    }
    val openPage: (ProfilePage) -> Unit = { p ->
        DiagLog.post("profile open ${p.name}"); page = p
        scope.launch { pageAnim.snapTo(0f); pageAnim.animateTo(1f, tween(LiveTune.profilePageMs, easing = ProfileEnterEase)) }
    }
    val backToMain: () -> Unit = {
        scope.launch { pageAnim.animateTo(0f, tween(LiveTune.profileCloseMs, easing = ProfileExitEase)); page = null }
    }
    LaunchedEffect(Unit) { sheet.animateTo(1f, tween(LiveTune.profileOpenMs, easing = ProfileEnterEase)) }
    Dialog(onDismissRequest = { if (page != null) backToMain() else close() },
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect {
            window?.run { setDimAmount(0f); clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND); setWindowAnimations(0) }
        }
        LaunchedEffect(window) { if (window == null) DiagLog.post("profile sheet: dialog window not found, platform dim/animation kept") }
        Box(Modifier.fillMaxSize()
            .drawBehind { drawRect(Color.Black, alpha = (LiveTune.profileDimAlpha * sheet.value).coerceIn(0f, 1f)) }
            .clickable(interactionSource = null, indication = null, onClick = close), contentAlignment = Alignment.BottomCenter) {
            Column(Modifier.graphicsLayer { translationY = (1f - sheet.value) * (size.height + 40.dp.toPx()) }
                .navigationBarsPadding().padding(horizontal = 10.dp, vertical = 10.dp).fillMaxWidth()
                .heightIn(max = 640.dp).clip(RoundedCornerShape(LiveTune.profileSheetCornerDp.dp)).background(MapsAppearance.panel)
                .clickable(interactionSource = null, indication = null) {} // taps inside do not close
                .verticalScroll(rememberScrollState()).padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 24.dp)) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Spacer(Modifier.weight(1f))
                    CloseButton(close)
                }
                MainPage(ctx, openPage)
            }
            page?.let { p ->
                Column(Modifier.fillMaxSize().graphicsLayer { translationY = (1f - pageAnim.value) * size.height }
                    .clip(RoundedCornerShape(topStart = LiveTune.profileSheetCornerDp.dp, topEnd = LiveTune.profileSheetCornerDp.dp))
                    .background(MapsAppearance.panel)
                    .clickable(interactionSource = null, indication = null) {}
                    .statusBarsPadding().padding(start = 16.dp, end = 16.dp, top = 12.dp)) {
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Box(Modifier.weight(1f)) { PageTitle(pageTitle(p)) }
                        CloseButton(backToMain)
                    }
                    Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).navigationBarsPadding().padding(bottom = 24.dp)) {
                        when (p) {
                            ProfilePage.Main -> Unit
                            ProfilePage.Places -> PlacesPage { pl -> DiagLog.post("profile pinned place tap"); onDismiss(); PlaceSearch.openPlace(pl) }
                            ProfilePage.Reports -> EmptyPage("No Reports", "Problems you report about the map show up here.")
                            ProfilePage.Offline -> OfflinePage(ctx, close)
                            ProfilePage.Preferences -> PreferencesPage(ctx)
                        }
                    }
                }
            }
        }
    }
}

private fun pageTitle(p: ProfilePage) = when (p) {
    ProfilePage.Main -> ""; ProfilePage.Places -> "Places"; ProfilePage.Reports -> "Reports"
    ProfilePage.Offline -> "Offline Maps"; ProfilePage.Preferences -> "Preferences"
}

@Composable
private fun CloseButton(onClick: () -> Unit) {
    Box(Modifier.size(42.dp).clip(CircleShape).background(ExtrasProvisional.groupColor).clickable(role = Role.Button, onClick = onClick), contentAlignment = Alignment.Center) {
        Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(15.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
    }
}

private val title17 @Composable get() = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground)
private val grey17 @Composable get() = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.secondary)

@Composable
private fun ColumnScope.MainPage(ctx: Context, open: (ProfilePage) -> Unit) {
    Image(painterResource(R.drawable.sf_person_crop_circle), "Account", Modifier.align(Alignment.CenterHorizontally).size(92.dp),
        colorFilter = ColorFilter.tint(Color(0xFF8E8E93)))
    Spacer(Modifier.height(14.dp))
    BasicText("Account", Modifier.align(Alignment.CenterHorizontally),
        style = TextStyle(fontFamily = MapsTypography.family, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
    BasicText("Sign in to your account ›", Modifier.align(Alignment.CenterHorizontally).clickable(role = Role.Button) {
        DiagLog.post("profile sign in (not available)"); Toast.makeText(ctx, "Sign-in isn't available yet", Toast.LENGTH_SHORT).show()
    }.padding(4.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, fontWeight = FontWeight.Medium, color = MapsAppearance.foreground))
    Spacer(Modifier.height(24.dp))
    GroupBox {
        ProfileRow(Color(0xFF7D7AFF), { Image(painterResource(R.drawable.sf_star_fill), null, Modifier.size(15.dp), colorFilter = ColorFilter.tint(Color.White)) },
            "Places", FavouritePlaces.items.size.toString()) { open(ProfilePage.Places) }
        RowDivider()
        ProfileRow(Color(0xFFFF453A), { BasicText("!", style = TextStyle(fontSize = 17.sp, fontWeight = FontWeight.Bold, color = Color.White)) },
            "Reports", "") { open(ProfilePage.Reports) }
        RowDivider()
        ProfileRow(Color(0xFF8E8E93), { Image(painterResource(R.drawable.sf_cloud_fill), null, Modifier.size(16.dp), colorFilter = ColorFilter.tint(Color.White)) },
            "Offline Maps", OfflineMaps.areas.size.takeIf { it > 0 }?.toString() ?: "Download") { open(ProfilePage.Offline) }
        RowDivider()
        ProfileRow(Color(0xFF8E8E93), { Image(painterResource(R.drawable.sf_line_3_horizontal), null, Modifier.size(15.dp), colorFilter = ColorFilter.tint(Color.White)) },
            "Preferences", modeName(RoutePrefs.defaultMode)) { open(ProfilePage.Preferences) }
    }
}

@Composable
private fun ColumnScope.PlacesPage(onPick: (PlaceResult) -> Unit) {
    GroupBox {
        ValueRow("Pinned", FavouritePlaces.items.size.toString())
        RowDivider()
        ValueRow("Guides", PlaceCollections.items.size.toString())
    }
    if (FavouritePlaces.items.isNotEmpty()) {
        Spacer(Modifier.height(20.dp))
        BasicText("Pinned", Modifier.padding(start = 4.dp, bottom = 8.dp), style = title17.copy(fontWeight = FontWeight.SemiBold))
        GroupBox {
            FavouritePlaces.items.forEachIndexed { i, p ->
                if (i > 0) RowDivider()
                Column(Modifier.fillMaxWidth().clickable(role = Role.Button) { onPick(p) }.padding(horizontal = 14.dp, vertical = 10.dp)) {
                    BasicText(p.name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = title17)
                    (p.type ?: p.address)?.let { BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis, style = grey17.copy(fontSize = 15.sp)) }
                }
            }
        }
    }
}

@Composable
private fun ColumnScope.EmptyPage(headline: String, body: String) {
    Spacer(Modifier.height(40.dp))
    BasicText(headline, Modifier.align(Alignment.CenterHorizontally), style = title17.copy(fontSize = 22.sp, fontWeight = FontWeight.Bold))
    Spacer(Modifier.height(6.dp))
    BasicText(body, Modifier.align(Alignment.CenterHorizontally).padding(horizontal = 24.dp), style = grey17.copy(fontSize = 15.sp))
    Spacer(Modifier.height(40.dp))
}

/** offlinePage — Profile > Offline Maps (OfflineMaps.kt), laid out as Apple's iOS 26 picture (support.apple.com/en-us/105084, looked at 2026-12-25):
 * white rounded box with one row per area = small pale green square with a map symbol (OURS, the iPhone shows a real picture of the area), name, grey
 * "131.6 MB of 395.9 MB", at the right a grey ring that fills blue around a blue square = stop; box with the centred blue "Download New Map" -> the
 * rectangle over the map (OfflineAreaPicker); "Settings": Downloads (blue square with a white arrow, "Wi-Fi Only"), Automatic Updates, Optimize
 * Storage; own box: Only Use Offline Maps, pale while there is no area. A tap on a finished area shows its red "Delete Map" (OURS: the iPhone has a
 * page for it). Not seen on a phone yet. */
@Composable
private fun ColumnScope.OfflinePage(ctx: Context, onMap: () -> Unit) {
    val maps = OfflineMaps; val running = maps.progress
    var open by remember { mutableStateOf<Long?>(null) }
    LaunchedEffect(Unit) { maps.refresh() }
    val rows = maps.areas + if (running != null && maps.areas.none { it.number == running.number }) listOf(OfflineMaps.Area(running.number, "Map Area", 0, false)) else emptyList()
    if (rows.isNotEmpty()) {
        GroupBox {
            rows.forEachIndexed { i, a ->
                if (i > 0) RowDivider()
                val loading = running?.takeIf { it.number == a.number }
                Row(Modifier.fillMaxWidth().clickable(enabled = loading == null, role = Role.Button) { open = if (open == a.number) null else a.number }
                    .padding(horizontal = 14.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Box(Modifier.size(44.dp).clip(RoundedCornerShape(6.dp)).background(Color(0xFFC9E8B0)), contentAlignment = Alignment.Center) {
                        Image(painterResource(R.drawable.sf_map_fill), null, Modifier.size(20.dp), colorFilter = ColorFilter.tint(Color.White))
                    }
                    Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                        BasicText(a.name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = title17)
                        BasicText(when { loading == null -> if (a.whole) maps.megabytes(a.bytes) else "Not finished"
                            loading.total <= 0 -> "Downloading…"
                            else -> "${maps.megabytes(loading.done)} of ${maps.megabytes(loading.total)}" }, style = grey17.copy(fontSize = 15.sp))
                    }
                    if (loading != null) StopRing(if (loading.total > 0) loading.done.toFloat() / loading.total else 0f) { maps.cancel() }
                    else if (!a.whole && running == null) TextButton("Continue", ChromeGlass.blue) { maps.resume(ctx, a) }
                }
                if (open == a.number && running == null) { RowDivider(); TextButton("Delete Map", ChromeGlass.red) { open = null; maps.remove(a) } }
            }
        }
        Spacer(Modifier.height(16.dp))
    }
    GroupBox {
        BasicText("Download New Map", Modifier.fillMaxWidth().height(58.dp).clickable(enabled = running == null, role = Role.Button) { maps.startPicking(); onMap() }
            .wrapContentSize(Alignment.Center), style = title17.copy(color = if (running == null) ChromeGlass.blue else ChromeGlass.gray, fontWeight = FontWeight.SemiBold))
    }
    maps.message?.let { BasicText(it, Modifier.padding(horizontal = 16.dp, vertical = 10.dp), style = grey17.copy(fontSize = 15.sp)) }
    Spacer(Modifier.height(24.dp))
    SectionHeader("Settings")
    GroupBox {
        Row(Modifier.fillMaxWidth().height(58.dp).clickable(role = Role.Button) { maps.set(ctx, wifiOnly = !maps.wifiOnly) }.padding(horizontal = 14.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Canvas(Modifier.size(30.dp)) {
                val u = size.width / 30
                drawRoundRect(ChromeGlass.blue, cornerRadius = CornerRadius(7 * u))
                for ((from, to) in listOf(Offset(15f, 8f) to Offset(15f, 22f), Offset(9.5f, 16.5f) to Offset(15f, 22f), Offset(20.5f, 16.5f) to Offset(15f, 22f)))
                    drawLine(Color.White, from * u, to * u, 2 * u, StrokeCap.Round)
            }
            BasicText("Downloads", Modifier.weight(1f).padding(start = 12.dp), style = title17)
            BasicText(if (maps.wifiOnly) "Wi-Fi Only" else "Wi-Fi & Cellular", style = grey17)
            Canvas(Modifier.padding(start = 8.dp).size(10.dp, 16.dp)) {   // two small grey arrow heads, up and down
                val u = size.width / 10
                for ((x, y, tip) in listOf(Triple(1f, 5.5f, 1.5f), Triple(9f, 5.5f, 1.5f), Triple(1f, 10.5f, 14.5f), Triple(9f, 10.5f, 14.5f)))
                    drawLine(ChromeGlass.gray, Offset(x, y) * u, Offset(5f, tip) * u, 1.5f * u, StrokeCap.Round)
            }
        }
        RowDivider()
        ExplainedSwitch("Automatic Updates", "Refreshes your maps periodically to keep them current", maps.autoUpdate) { maps.set(ctx, autoUpdate = it) }
        RowDivider()
        ExplainedSwitch("Optimize Storage", "Automatically remove downloaded maps you haven’t used in a while", maps.optimize) { maps.set(ctx, optimize = it) }
    }
    Spacer(Modifier.height(16.dp))
    val some = maps.areas.any { it.whole }
    GroupBox {
        ExplainedSwitch("Only Use Offline Maps", "Use downloaded maps even when you have an internet connection", maps.onlyOffline, some || maps.onlyOffline) { maps.set(ctx, onlyOffline = it) }
    }
    BasicText("Keep the app open while a map downloads. Satellite, directions and street addresses still need internet.",
        Modifier.padding(horizontal = 16.dp, vertical = 12.dp), style = grey17.copy(fontSize = 13.sp))
}
/** explainedSwitch — title with a grey explanation of up to two lines under it, green capsule switch at the right; pale when it can't be used. */
@Composable
private fun ExplainedSwitch(title: String, text: String, on: Boolean, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().graphicsLayer { alpha = if (enabled) 1f else 0.4f }.toggleable(value = on, enabled = enabled, role = Role.Switch, onValueChange = onChange)
        .semantics { contentDescription = title }.padding(horizontal = 14.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(end = 12.dp)) {
            BasicText(title, style = title17)
            BasicText(text, style = grey17.copy(fontSize = 15.sp))
        }
        Box(Modifier.width(51.dp).height(31.dp).clip(CircleShape).background(if (on) Color(0xFF34C759) else Color(0x29787880)).padding(2.dp),
            contentAlignment = if (on) Alignment.CenterEnd else Alignment.CenterStart) { Box(Modifier.size(27.dp).clip(CircleShape).background(Color.White)) }
    }
}
/** stopRing — grey ring, 28 pt, filled blue clockwise as far as the download is, blue rounded square in the middle; a tap stops it. */
@Composable
private fun StopRing(part: Float, onClick: () -> Unit) {
    Canvas(Modifier.size(44.dp).clip(CircleShape).clickable(role = Role.Button, onClickLabel = "Stop", onClick = onClick)) {
        val u = size.width / 44; val at = Offset(8 * u, 8 * u); val ring = Size(28 * u, 28 * u)
        drawArc(Color(0x33787880), 0f, 360f, false, at, ring, style = Stroke(3 * u))
        drawArc(ChromeGlass.blue, -90f, 360 * part.coerceIn(0f, 1f), false, at, ring, style = Stroke(3 * u, cap = StrokeCap.Round))
        drawRoundRect(ChromeGlass.blue, Offset(17 * u, 17 * u), Size(10 * u, 10 * u), CornerRadius(2 * u))
    }
}
/** textButton — coloured words, 44 pt high, no box around them. */
@Composable
private fun TextButton(text: String, color: Color, onClick: () -> Unit) {
    BasicText(text, Modifier.height(44.dp).clickable(role = Role.Button, onClick = onClick).padding(horizontal = 14.dp).wrapContentHeight(Alignment.CenterVertically),
        style = title17.copy(color = color))
}

/** Purpose/Invocation: profile Preferences includes the persisted blur comparison controls.
 * Contract: header selection is exclusive; each renderer is disabled below its required SDK. Photo blur is an
 * independent on/off switch, and Off selects the original Dialog rather than a zero-alpha renderer.
 * Visual: existing grouped rows/checkmarks/switch styling, below Appearance; header text/size unchanged.
 * Verification: preference load/set and both renderer call paths reviewed; device comparison pending. */
@Composable
private fun ColumnScope.PreferencesPage(ctx: Context) {
    // mapDisplaySection — "Map" box at the top of Preferences: three iOS-style green switches that used to float over the
    // map (owner 2026-12-23). Same saved values and native calls as before (com.iosmaps.core.MapDisplay).
    SectionHeader("Map")
    GroupBox {
        SwitchRow("3D buildings", MapDisplay.oblique) { MapDisplay.setOblique(ctx, it) }
        RowDivider()
        SwitchRow("Satellite", MapDisplay.satellite) { MapDisplay.setSatellite(ctx, it) }
        RowDivider()
        SwitchRow("Lanes & crosswalks", MapDisplay.markings) { MapDisplay.setMarkings(ctx, it) }
        RowDivider()
        // buildingLinesRow — green switch: thin grey outlines around the buildings of the flat map.
        SwitchRow("Building lines", MapDisplay.buildingLines) { MapDisplay.setBuildingLines(ctx, it) }
        RowDivider()
        // placeIconsRow — green switch: the round place icons and their names on the map (shops, stations, parks).
        SwitchRow("Place Icons", MapDisplay.placeIcons) { MapDisplay.setPlaceIcons(ctx, it) }
        RowDivider()
        // indoorMapsRow — green switch: floor plans of airports, malls and stations with the floor button.
        SwitchRow("Indoor maps", MapDisplay.indoor) { MapDisplay.setIndoor(ctx, it) }
        RowDivider()
        // hikingMapRow — green switch: brown, green and grey height lines with their heights, in mountains.
        SwitchRow("Hiking map", MapDisplay.hiking) { MapDisplay.setHiking(ctx, it) }
        RowDivider()
        // newLandPositionRow — green switch: off puts the land of the far zoomed-out globe back where it was before.
        SwitchRow("New land position", MapDisplay.exactGlobe) { MapDisplay.setExactGlobe(ctx, it) }
        RowDivider()
        // statusBoxRow — hides the small black status/error text box at the map's top left (MainActivity CoreStatus).
        SwitchRow("Status box", MapDisplay.statusBox) { MapDisplay.setStatusBox(ctx, it) }
    }
    Spacer(Modifier.height(20.dp))
    // mapWhileZoomingRows — one choice of four, grey explanation under each, blue check mark at the chosen one.
    SectionHeader("Map while zooming")
    GroupBox {
        MapDisplay.zoomChanges.forEachIndexed { i, (name, text) ->
            if (i > 0) RowDivider()
            Row(Modifier.fillMaxWidth().clickable(role = Role.RadioButton) { MapDisplay.setZoomChange(ctx, i) }.padding(horizontal = 14.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f).padding(end = 12.dp)) {
                    BasicText(name, style = title17)
                    BasicText(text, style = grey17.copy(fontSize = 15.sp))
                }
                if (MapDisplay.zoomChange == i) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
    }
    Spacer(Modifier.height(20.dp))
    // updateCheckRow — green switch: on = look for a newer build when the app opens (core/Updater.kt, owner 2026-12-23).
    SectionHeader("App")
    GroupBox { SwitchRow("Check for updates", com.iosmaps.core.Updater.enabled) { com.iosmaps.core.Updater.setEnabled(ctx, it) } }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Directions")
    GroupBox {
        listOf(TravelMode.Drive, TravelMode.Walk, TravelMode.Transit, TravelMode.Cycle).forEachIndexed { i, m ->
            if (i > 0) RowDivider()
            Row(Modifier.fillMaxWidth().height(50.dp).clickable(role = Role.RadioButton) { RoutePrefs.setMode(ctx, m) }.padding(horizontal = 14.dp),
                verticalAlignment = Alignment.CenterVertically) {
                BasicText(modeName(m), Modifier.weight(1f), style = title17)
                if (RoutePrefs.defaultMode == m) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Driving")
    GroupBox {
        SwitchRow("Avoid Tolls", RoutePrefs.avoidTolls) { RoutePrefs.setAvoid(ctx, it, RoutePrefs.avoidHighways) }
        RowDivider()
        SwitchRow("Avoid Highways", RoutePrefs.avoidHighways) { RoutePrefs.setAvoid(ctx, RoutePrefs.avoidTolls, it) }
        RowDivider()
        // trafficAlertsRow — green switch: Apple's alerts during a drive (crash ahead, faster route), same value as in the trip's Voice & Settings.
        val trip = com.iosmaps.core.nav.NavTrip
        val saved = ctx.getSharedPreferences(trip.SETTINGS, Context.MODE_PRIVATE)
        var alerts by androidx.compose.runtime.remember { mutableStateOf(saved.getBoolean(trip.KEY_TRAFFIC_ALERTS, true)) }
        SwitchRow("Traffic Alerts", alerts) { alerts = it; saved.edit().putBoolean(trip.KEY_TRAFFIC_ALERTS, it).apply(); trip.pushSettings() }
        RowDivider()
        // navColorsRow — green switch: Apple's navigation colours on the map during a trip; off = the normal map colours. Same value as on the trip's Map card.
        var navColors by androidx.compose.runtime.remember { mutableStateOf(saved.getBoolean(trip.KEY_NAV_COLORS, true)) }
        SwitchRow("Navigation Colors", navColors) { navColors = it; saved.edit().putBoolean(trip.KEY_NAV_COLORS, it).apply(); com.iosmaps.core.NativeCore.setNavColours(it) }
    }
    // iOS sim frames 2026-12-06: Walking / Cycling avoid switches, Transit kind checkmarks, then Maps Settings +
    // Enable Notifications links. Only Transit changes Google routes (see RoutePrefs).
    Spacer(Modifier.height(20.dp))
    SectionHeader("Walking")
    GroupBox {
        FlagSwitch(ctx, "Avoid Hills", "walk_hills"); RowDivider()
        FlagSwitch(ctx, "Avoid Busy Roads", "walk_busy"); RowDivider()
        FlagSwitch(ctx, "Avoid Stairs", "walk_stairs")
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Cycling")
    GroupBox {
        FlagSwitch(ctx, "Avoid Hills", "cycle_hills"); RowDivider()
        FlagSwitch(ctx, "Avoid Busy Roads", "cycle_busy")
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Transit")
    GroupBox {
        listOf("Bus" to "t_bus", "Subway & Light Rail" to "t_subway", "Commuter Rail" to "t_rail", "Ferry" to "t_ferry").forEachIndexed { i, (label, key) ->
            if (i > 0) RowDivider()
            Row(Modifier.fillMaxWidth().height(50.dp).clickable(role = Role.Checkbox) { RoutePrefs.setFlag(ctx, key, !RoutePrefs.flag(key)) }.padding(horizontal = 14.dp),
                verticalAlignment = Alignment.CenterVertically) {
                BasicText(label, Modifier.weight(1f), style = title17)
                if (RoutePrefs.flag(key)) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
    }
    Spacer(Modifier.height(20.dp))
    GroupBox {
        LinkRow("Maps Settings") {
            android.content.Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:" + ctx.packageName))
        }
        RowDivider()
        LinkRow("Enable Notifications") {
            android.content.Intent(android.provider.Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(android.provider.Settings.EXTRA_APP_PACKAGE, ctx.packageName)
        }
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Appearance")
    GroupBox {
        AppearanceMode.entries.forEachIndexed { i, choice ->
            if (i > 0) RowDivider()
            Row(Modifier.fillMaxWidth().height(50.dp).clickable(role = Role.RadioButton) { MapsAppearance.select(ctx, choice) }.padding(horizontal = 14.dp),
                verticalAlignment = Alignment.CenterVertically) {
                BasicText(choice.label, Modifier.weight(1f), style = title17)
                if (MapsAppearance.mode == choice) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
        RowDivider()
        // Developer A/B moved here from the old Appearance menu (user 2026-12-04 search pull-up lag test).
        SwitchRow("iOS search look", LiveTune.iosSearchLook) {
            LiveTune.iosSearchLook = it
            ctx.getSharedPreferences("iosmaps_dev", Context.MODE_PRIVATE).edit().putBoolean("ios_search_look", it).apply()
            DiagLog.post("devflag toggle iosSearchLook=$it")
        }
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Header blur")
    GroupBox {
        HeaderBlurEngine.entries.forEachIndexed { index, engine ->
            if (index > 0) RowDivider()
            val available = engine.available
            Row(Modifier.fillMaxWidth().height(50.dp)
                .clickable(enabled = available, role = Role.RadioButton) { BlurPreferences.selectHeader(ctx, engine) }
                .padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                BasicText(if (available) engine.label else "${engine.label} · API ${engine.minSdk}+", Modifier.weight(1f),
                    style = if (available) title17 else grey17)
                if (BlurPreferences.header == engine) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
    }
    Spacer(Modifier.height(20.dp))
    SectionHeader("Photo backdrop")
    GroupBox {
        SwitchRow("Background blur", BlurPreferences.photoBackdrop) { BlurPreferences.setPhotoBackdrop(ctx, it) }
        PhotoBackdropEngine.entries.forEach { engine ->
            RowDivider()
            Row(Modifier.fillMaxWidth().height(50.dp)
                .clickable(enabled = engine.available, role = Role.RadioButton) { BlurPreferences.selectPhotoEngine(ctx, engine) }
                .padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                BasicText(if (engine.available) engine.label else "${engine.label} · API ${engine.minSdk}+",
                    Modifier.weight(1f), style = if (engine.available) title17 else grey17)
                if (BlurPreferences.photoEngine == engine) BasicText("✓", style = title17.copy(color = ChromeGlass.blue, fontWeight = FontWeight.SemiBold))
            }
        }
    }
    if (BlurPreferences.photoEngine == PhotoBackdropEngine.NativeWindow) {
        BasicText("Native blur follows the device's blur and power-saving support.",
            Modifier.padding(horizontal = 14.dp, vertical = 8.dp), style = grey17.copy(fontSize = 13.sp))
    }
}

private fun modeName(m: TravelMode) = when (m) {
    TravelMode.Drive -> "Driving"; TravelMode.Walk -> "Walking"; TravelMode.Transit -> "Transit"; TravelMode.Cycle -> "Cycling"; TravelMode.Ride -> "Ride"
}

/** iOS grouped-list section label: small grey text above each box (sim frames 2026-12-06). */
@Composable
private fun SectionHeader(text: String) {
    BasicText(text, Modifier.padding(start = 16.dp, bottom = 6.dp), style = grey17.copy(fontSize = 13.sp))
}

@Composable
private fun FlagSwitch(ctx: Context, title: String, key: String) = SwitchRow(title, RoutePrefs.flag(key)) { RoutePrefs.setFlag(ctx, key, it) }

/** Blue link row (Maps Settings / Enable Notifications) -> opens the matching Android settings screen. */
@Composable
private fun LinkRow(title: String, intent: () -> android.content.Intent) {
    val ctx = LocalContext.current
    BasicText(title, Modifier.fillMaxWidth().height(50.dp).clickable(role = Role.Button) {
        try { ctx.startActivity(intent().addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)); DiagLog.post("profile link $title") }
        catch (e: android.content.ActivityNotFoundException) { DiagLog.post("profile link $title failed: ${e.message}") }
    }.padding(horizontal = 14.dp).wrapContentHeight(Alignment.CenterVertically), style = title17.copy(color = ChromeGlass.blue))
}

@Composable
private fun PageTitle(text: String) {
    BasicText(text, Modifier.padding(start = 4.dp, top = 4.dp, bottom = 16.dp),
        style = TextStyle(fontFamily = MapsTypography.family, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
}

@Composable
private fun GroupBox(content: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(ExtrasProvisional.groupColor), content = content)
}

@Composable
private fun RowDivider() {
    Box(Modifier.padding(start = 58.dp, end = 14.dp).fillMaxWidth().height(0.5.dp).background(MapsAppearance.secondary.copy(alpha = 0.3f)))
}

/** profileRow — 50 pt row: 31 pt coloured circle icon, title, grey value, grey ›. */
@Composable
private fun ProfileRow(circle: Color, icon: @Composable () -> Unit, title: String, value: String, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(50.dp).clickable(role = Role.Button, onClick = onClick).padding(start = 10.dp, end = 14.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(31.dp).clip(CircleShape).background(circle), contentAlignment = Alignment.Center) { icon() }
        Spacer(Modifier.width(10.dp))
        BasicText(title, Modifier.weight(1f), style = title17)
        if (value.isNotEmpty()) BasicText(value, style = grey17)
        Spacer(Modifier.width(8.dp))
        Image(painterResource(R.drawable.sf_chevron_right), null, Modifier.height(12.dp), colorFilter = ColorFilter.tint(MapsAppearance.secondary))
    }
}

@Composable
private fun ValueRow(title: String, value: String) {
    Row(Modifier.fillMaxWidth().height(50.dp).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(title, Modifier.weight(1f), style = title17); BasicText(value, style = grey17)
    }
}

/** switchRow — title + iOS-style green capsule switch (51x31). */
@Composable
private fun SwitchRow(title: String, on: Boolean, onChange: (Boolean) -> Unit) {
    // toggleable + label: the row reports its on/off state and name to accessibility (CI tests find the map switches by name)
    Row(Modifier.fillMaxWidth().height(50.dp).toggleable(value = on, role = Role.Switch, onValueChange = onChange)
        .semantics { contentDescription = title }.padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically) {
        BasicText(title, Modifier.weight(1f), style = title17)
        Box(Modifier.width(51.dp).height(31.dp).clip(CircleShape).background(if (on) Color(0xFF34C759) else Color(0x29787880)).padding(2.dp),
            contentAlignment = if (on) Alignment.CenterEnd else Alignment.CenterStart) {
            Box(Modifier.size(27.dp).clip(CircleShape).background(Color.White))
        }
    }
}
