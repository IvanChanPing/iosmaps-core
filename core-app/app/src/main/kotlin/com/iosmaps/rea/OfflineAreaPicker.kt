package com.iosmaps.rea

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.iosmaps.core.NativeCore
import kotlinx.coroutines.delay

/**
 * OfflineAreaPicker — lies over the whole map after "Download New Map" (Profile > Offline Maps). After Apple's guide (support.apple.com "Download
 * offline maps on iPhone", 2026-12-25): "framed by a rectangle with handles, which can be moved to change the size of the map to download", the
 * size "near the bottom", "Cancel and Download buttons at the bottom".
 * Look: the map outside the rectangle is darker; white frame with a white dot at each corner; at the bottom a panel with the area's name, its size
 * and two capsules, grey "Cancel" and blue "Download". Drag a dot = size, drag inside = move. The map itself stays still meanwhile (OURS: on the
 * iPhone it can be moved under the frame). Sizes and colours measured by nobody yet: OURS. Not seen on a phone yet.
 */
@Composable
internal fun OfflineAreaPicker() {
    if (!OfflineMaps.picking) return
    val ctx = LocalContext.current
    BackHandler { OfflineMaps.stopPicking() }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val w = constraints.maxWidth.toFloat(); val h = constraints.maxHeight.toFloat()
        val dp = w / maxWidth.value; val touch = 36 * dp
        val room = Rect(16 * dp, 72 * dp, w - 16 * dp, maxOf(h - 230 * dp, 160 * dp))
        val least = minOf(96 * dp, minOf(room.width, room.height) / 2)   // a phone lying on its side has little room
        var frame by remember(w, h) { mutableStateOf(Rect(room.center, minOf(room.width, room.height) * 0.42f)) }
        LaunchedEffect(frame) {   // the size is asked for when the finger rests
            OfflineMaps.clearOffer(); delay(450)
            val at = listOf(frame.topLeft, frame.topRight, frame.bottomLeft, frame.bottomRight).map { NativeCore.unproject(it.x, it.y) }
            if (at.any { it == null }) OfflineMaps.say("Move the frame off the sky.")
            else at.filterNotNull().let { p -> OfflineMaps.offer(ctx, AppleSearch.Region(p.minOf { it[0] }, p.minOf { it[1] }, p.maxOf { it[0] }, p.maxOf { it[1] })) }
        }
        Canvas(Modifier.fillMaxSize().pointerInput(w, h) {
            var part = 0   // 1 left, 2 top, 4 right, 8 bottom, 16 all of it
            detectDragGestures(onDragStart = { p ->
                val x = if (kotlin.math.abs(p.x - frame.left) < touch) 1 else if (kotlin.math.abs(p.x - frame.right) < touch) 4 else 0
                val y = if (kotlin.math.abs(p.y - frame.top) < touch) 2 else if (kotlin.math.abs(p.y - frame.bottom) < touch) 8 else 0
                part = if (x != 0 && y != 0) x or y else if (frame.contains(p)) 16 else 0
            }) { change, d ->
                change.consume()
                frame = if (part == 16) frame.translate(d.x.coerceIn(minOf(0f, room.left - frame.left), maxOf(0f, room.right - frame.right)), d.y.coerceIn(minOf(0f, room.top - frame.top), maxOf(0f, room.bottom - frame.bottom)))
                else Rect(if (part and 1 != 0) (frame.left + d.x).coerceIn(room.left, frame.right - least) else frame.left,
                    if (part and 2 != 0) (frame.top + d.y).coerceIn(room.top, frame.bottom - least) else frame.top,
                    if (part and 4 != 0) (frame.right + d.x).coerceIn(frame.left + least, room.right) else frame.right,
                    if (part and 8 != 0) (frame.bottom + d.y).coerceIn(frame.top + least, room.bottom) else frame.bottom)
            }
        }) {
            val shade = Color(0x73000000)
            drawRect(shade, Offset.Zero, Size(w, frame.top)); drawRect(shade, Offset(0f, frame.bottom), Size(w, h - frame.bottom))
            drawRect(shade, Offset(0f, frame.top), Size(frame.left, frame.height)); drawRect(shade, Offset(frame.right, frame.top), Size(w - frame.right, frame.height))
            drawRoundRect(Color.White, frame.topLeft, frame.size, CornerRadius(4 * dp), Stroke(3 * dp))
            for (c in listOf(frame.topLeft, frame.topRight, frame.bottomLeft, frame.bottomRight)) { drawCircle(Color(0x40000000), 10 * dp, c); drawCircle(Color.White, 9 * dp, c) }
        }
        val o = OfflineMaps.offered
        Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().navigationBarsPadding().padding(10.dp).clip(RoundedCornerShape(LiveTune.profileSheetCornerDp.dp))
            .background(MapsAppearance.panel).clickable(interactionSource = null, indication = null) {}.padding(18.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            BasicText(o?.name ?: "New Offline Map", maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = TextStyle(fontFamily = MapsTypography.family, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
            BasicText(OfflineMaps.message ?: when { o == null -> "Checking the size…"; o.bytes == 0L -> "Already on this phone"; else -> OfflineMaps.megabytes(o.bytes) },
                Modifier.padding(top = 2.dp, bottom = 14.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = MapsAppearance.secondary))
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Capsule("Cancel", ExtrasProvisional.groupColor, MapsAppearance.foreground, Modifier.weight(1f)) { OfflineMaps.stopPicking() }
                Capsule("Download", if (o != null) ChromeGlass.blue else ChromeGlass.blue.copy(alpha = 0.4f), Color.White, Modifier.weight(1f)) {
                    OfflineMaps.offered?.let { OfflineMaps.download(ctx, it) }
                    if (!OfflineMaps.picking) android.widget.Toast.makeText(ctx, "Downloading. See Offline Maps in your profile.", android.widget.Toast.LENGTH_LONG).show()
                }
            }
        }
    }
}

@Composable
private fun Capsule(text: String, fill: Color, ink: Color, modifier: Modifier, onClick: () -> Unit) {
    BasicText(text, modifier.height(50.dp).clip(RoundedCornerShape(50)).background(fill).clickable(role = Role.Button, onClick = onClick).wrapContentSize(Alignment.Center),
        style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = ink))
}
