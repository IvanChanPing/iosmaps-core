package com.iosmaps.rea

import android.view.WindowManager
import androidx.annotation.RequiresApi
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.DialogWindowProvider
import java.util.function.Consumer

/** Purpose: use Android's compositor blur behind the selected photo Dialog, not a bitmap substitute.
 * Invocation: PhotoPresentationDialog only when native mode and its On switch are selected on API31+.
 * Contract: the owned Dialog window alone is modified. Observe runtime blur availability; retain the
 * original platform dim when unavailable. Remove the listener and blur flag/radius on disposal.
 * Visual: background softens with the same opening progress while photo/text remain sharp.
 * Verification: official WindowManager contract and source checks; device compositor comparison pending. */
@RequiresApi(31)
@Composable
internal fun NativePhotoBackdrop(radiusDp: Float) {
    val window = (LocalView.current.parent as? DialogWindowProvider)?.window ?: return
    val manager = window.windowManager
    var supported by remember(manager) { mutableStateOf(manager.isCrossWindowBlurEnabled) }
    val radiusPx = with(LocalDensity.current) { radiusDp.dp.roundToPx() }
    DisposableEffect(window, manager) {
        val listener = Consumer<Boolean> { supported = it }
        manager.addCrossWindowBlurEnabledListener(listener)
        onDispose {
            manager.removeCrossWindowBlurEnabledListener(listener)
            window.clearFlags(WindowManager.LayoutParams.FLAG_BLUR_BEHIND)
            window.attributes = window.attributes.apply { setBlurBehindRadius(0) }
        }
    }
    SideEffect {
        if (supported) window.addFlags(WindowManager.LayoutParams.FLAG_BLUR_BEHIND)
        else window.clearFlags(WindowManager.LayoutParams.FLAG_BLUR_BEHIND)
        window.attributes = window.attributes.apply { setBlurBehindRadius(if (supported) radiusPx else 0) }
    }
}
