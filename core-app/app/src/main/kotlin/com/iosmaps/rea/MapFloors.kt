package com.iosmaps.rea

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.iosmaps.core.NativeCore
import com.iosmaps.core.R
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withContext

/**
 * MapFloors: the floating floor button of indoor maps (airports, malls, stations), built from the iPhone's own Maps.app 26.1 (VenueFloorViewController,
 * VenueFloorPickerCell, VenuesManager, IOSFloatingControls; owner 2026-12-25 "Build it from iOS"). The native core (indoor.hpp) says which place is in the
 * middle of the map, its floors and the one shown; no place or fewer than two floors = no button.
 * Closed: a glass circle with the short name of the shown floor ("L3"). A tap opens the list of all floors, highest first, over the other floating buttons,
 * which are hidden meanwhile. A floor chosen there is shown by every building of the place and the map stops following the location. The x above the list or a
 * tap on the map closes it.
 */
internal object MapFloors {
    class Floor(val ordinal: Int, val shortName: String, val name: String)
    private var last: String? = null
    private var place = 0L
    var floors by mutableStateOf<List<Floor>>(emptyList()); private set
    var shown by mutableStateOf(0); private set
    var open by mutableStateOf(false)
    var onChosen: () -> Unit = {}   // ReaActivity: stop following the location

    private fun take(text: String?) {
        if (text == last) return
        last = text
        val rows = text?.trimEnd('\n')?.split('\n').orEmpty()
        val head = rows.firstOrNull()?.split('\t')
        place = head?.getOrNull(0)?.toLongOrNull() ?: 0L
        shown = head?.getOrNull(1)?.toIntOrNull() ?: 0
        if (rows.isEmpty()) { open = false; return }   // the names stay while the button fades out
        floors = rows.drop(1).mapNotNull { r -> r.split('\t').let { p -> p[0].toIntOrNull()?.let { Floor(it, p.getOrElse(1) { "" }, p.getOrElse(2) { "" }) } } }
    }
    val visible get() = lastSeen
    private var lastSeen by mutableStateOf(false)

    /** Asks the core a few times a second, only where floors can show at all (Apple: from zoom 16, which is our 17 at most). */
    suspend fun watch() {
        snapshotFlow { MapChromeState.zoom >= 15.5f }.distinctUntilChanged().collectLatest { near ->
            if (!near) { take(null); lastSeen = false }
            while (near) {
                take(withContext(Dispatchers.Default) { NativeCore.indoorFloors()?.toString(Charsets.UTF_8) })
                lastSeen = last != null
                delay(300)
            }
        }
    }
    fun choose(floor: Floor) {
        shown = floor.ordinal; last = null
        NativeCore.setFloor(place, floor.ordinal)
        onChosen()
        DiagLog.post("floor chosen ${floor.shortName} (${floor.ordinal})")
    }
    fun label(f: Floor) = f.shortName.ifEmpty { f.name.ifEmpty { f.ordinal.toString() } }
}

private object FloorLook {
    const val ms = 250                       // UIView default timing
    val row = 37.5.dp                        // cellHeight: line height of the 18 pt font + 16
    val side = 5.dp                          // room beside the text
    val inset = 4.dp                         // around the fill behind the shown floor
    val close = 32.dp; val closeSymbol = 17.dp; val gap = 8.dp
    val fill get() = Color(0xFF767680).copy(alpha = if (MapsAppearance.night) 0.24f else 0.12f)   // tertiarySystemFill
}

@Composable
private fun FloorName(text: String) = BasicText(
    text, Modifier.padding(horizontal = FloorLook.side), maxLines = 1,
    autoSize = TextAutoSize.StepBased(minFontSize = 4.5.sp, maxFontSize = 18.sp, stepSize = 0.5.sp),   // minimumScaleFactor 0.25
    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 18.sp, fontWeight = FontWeight.Medium, color = MapsAppearance.foreground, textAlign = TextAlign.Center),
)

/** floorButton: glass circle as wide as the buttons under it, with the short name of the shown floor; a tap opens the list. */
@Composable
internal fun FloorButton(size: Dp, enabled: Boolean) {
    val floor = MapFloors.floors.firstOrNull { it.ordinal == MapFloors.shown } ?: MapFloors.floors.firstOrNull() ?: return
    Box(
        Modifier.size(size).glass(CircleShape).semantics { contentDescription = floor.name.ifEmpty { MapFloors.label(floor) } }
            .clickable(enabled = enabled, role = Role.Button) { MapFloors.open = true; DiagLog.post("floor list open n=${MapFloors.floors.size}") },
        contentAlignment = Alignment.Center,
    ) { FloorName(MapFloors.label(floor)) }
}

/** floorList: x circle above a glass capsule with every floor of the place; a round grey fill behind the shown one, which is scrolled to the middle. */
@Composable
internal fun FloorList(size: Dp, modifier: Modifier) {
    val timing = tween<Float>(FloorLook.ms, easing = FastOutSlowInEasing)
    val grow = tween<androidx.compose.ui.unit.IntSize>(FloorLook.ms, easing = FastOutSlowInEasing)
    AnimatedVisibility(MapFloors.open && MapFloors.visible, modifier, enter = fadeIn(timing) + expandVertically(grow, Alignment.Bottom), exit = fadeOut(timing) + shrinkVertically(grow, Alignment.Bottom)) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(FloorLook.gap)) {
            Box(
                Modifier.size(FloorLook.close).glass(CircleShape).clickable(role = Role.Button) { MapFloors.open = false; DiagLog.post("floor list closed") },
                contentAlignment = Alignment.Center,
            ) { Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(FloorLook.closeSymbol * 0.7f), colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f))) }
            val scroll = rememberScrollState()
            val row = with(LocalDensity.current) { FloorLook.row.toPx() }
            LaunchedEffect(MapFloors.shown, MapFloors.floors) {
                val at = MapFloors.floors.indexOfFirst { it.ordinal == MapFloors.shown }
                val room = snapshotFlow { scroll.viewportSize }.first { it > 0 }
                if (at >= 0) scroll.animateScrollTo((row * (at + 0.5f) - room / 2f).toInt().coerceAtLeast(0), tween(FloorLook.ms))
            }
            // OURS: at most half of the screen; the iPhone fills the room above the buttons.
            Column(Modifier.width(size).glass(RoundedCornerShape(size / 2)).heightIn(max = (LocalConfiguration.current.screenHeightDp / 2).dp).verticalScroll(scroll).padding(vertical = FloorLook.inset)) {
                for (floor in MapFloors.floors) {
                    val on = floor.ordinal == MapFloors.shown
                    Box(
                        Modifier.width(size).height(FloorLook.row).semantics { contentDescription = floor.name.ifEmpty { MapFloors.label(floor) }; selected = on }
                            .clickable(role = Role.Button) { MapFloors.choose(floor) }
                            .padding(horizontal = FloorLook.inset).clip(RoundedCornerShape(FloorLook.row / 2)).then(if (on) Modifier.background(FloorLook.fill) else Modifier),
                        contentAlignment = Alignment.Center,
                    ) { FloorName(MapFloors.label(floor)) }
                }
            }
        }
    }
}
