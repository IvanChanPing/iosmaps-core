package com.iosmaps.rea

import androidx.compose.animation.core.LinearEasing
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.draw.blur as composeBlur
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.blur.BlurRadiusSpec
import androidx.compose.ui.layout.layout
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.offset
import dev.chrisbanes.haze.HazeInput
import dev.chrisbanes.haze.HazePerformanceMode
import dev.chrisbanes.haze.HazeProgressive
import dev.chrisbanes.haze.blur.HazeBlurStyle
import dev.chrisbanes.haze.blur.HazeColorEffect
import dev.chrisbanes.haze.blur.hazeBlur
import io.github.suqi8.coui.kmp.blur.ProgressiveBlur
import io.github.suqi8.coui.kmp.blur.progressiveTextureBlur
import com.skydoves.cloudy.CloudyProgressive
import com.skydoves.cloudy.cloudy
import com.kyant.backdrop.drawPlainBackdrop
import com.kyant.backdrop.effects.blur
import dev.blurengine.mrsluffy.compose.blurSurface
import dev.blurengine.mrsluffy.core.BlurGradient

/** Purpose: one progressive header backdrop for both existing place-card modes.
 * Invocation: HomeCard and separate PlaceCard draw this before their unchanged header controls.
 * Contract: callers supply their actual header measurement and selected lazy source; latest providers keep
 * place changes current. Snapshot reads update style/drawing, not header geometry. The decorative
 * tail never participates in measurement or input. Android 12's linear progressive path uses Quality;
 * Android 13+ uses Haze's progressive shader. Older Android retains the existing scrim fallback.
 * Visual: blur strength rises continuously from zero at the bottom to maximum at the top, with no
 * constant-strength header band. Opacity feathers only at the very bottom, not across the blur ramp.
 * Preferences selects Haze or API-33-gated COUI, using the same radius, tail, scroll reveal and list.
 * COUI uses its progressiveTextureBlur full-to-clear pipeline, no tint/noise/highlight, not a Haze alias.
 * Additional choices call their own renderers: Cloudy and Blur Engine fade uniform blur, Kyant is
 * deliberately uniform, as labeled in Preferences. These comparison modes are not claimed to match iOS.
 * Native Compose uses the shared Kyant source recorder without Kyant effects, then the official
 * BlurRadiusSpec vertical gradient. Foreground controls remain outside that blurred layer.
 * Verification: Haze 2.2 contracts, Kotlin PSI and caller/geometry checks; device/GPU acceptance pending. */
@Composable
internal fun BoxScope.PlaceHeaderBackdrop(
    enabled: Boolean,
    hazeState: HeaderBlurSources,
    headerHeightPx: () -> Int,
    listState: () -> LazyListState?,
    glass: () -> Float = { 0f }, // the map shows blurred through the card: then nothing solid lies under the resting header
) {
    val currentHeader by rememberUpdatedState(headerHeightPx)
    val currentList by rememberUpdatedState(listState)
    val density = LocalDensity.current
    val fadePx = with(density) { LiveTune.placeHeaderSolidFadeDp.dp.toPx() }
    val tailPx = with(density) { LiveTune.placeHeaderEdgeFadeDp.dp.roundToPx() }.coerceAtLeast(0)
    val blendPx = with(density) { LiveTune.placeHeaderEdgeBlendDp.dp.toPx() }.coerceAtLeast(1f)
    val scrollAlpha: () -> Float = {
        val list = currentList()
        when {
            currentHeader() <= 0 || list == null -> 0f
            list.firstVisibleItemIndex > 0 -> 1f
            else -> (list.firstVisibleItemScrollOffset / fadePx.coerceAtLeast(1f)).coerceIn(0f, 1f)
        }
    }
    val currentScrollAlpha by rememberUpdatedState(scrollAlpha)
    val solidAlpha: () -> Float = { if (LiveTune.placeHeaderSolidAtRest) 1f - currentScrollAlpha() else 0f }
    val needsBlur by remember(enabled, LiveTune.placeHeaderSolidAtRest) {
        derivedStateOf { enabled && currentScrollAlpha() > 0f }
    }
    LaunchedEffect(needsBlur, enabled) {
        if (enabled) DiagLog.post("perf: place header blur visible=$needsBlur")
    }
    val progressiveEnabled = LiveTune.placeHeaderProgressive &&
        (android.os.Build.VERSION.SDK_INT >= 33 ||
            (android.os.Build.VERSION.SDK_INT in 31..32 && LiveTune.placeHeaderProgressiveOn12))
    val mode = if (android.os.Build.VERSION.SDK_INT in 31..32 && progressiveEnabled)
        HazePerformanceMode.Quality else HazePerformanceMode.Fixed(LiveTune.placeHeaderBlurQuality.coerceIn(0f, 1f))
    val style = remember(tailPx, blendPx, progressiveEnabled,
        LiveTune.placeHeaderBlurDp, LiveTune.placeHeaderTintAlpha, LiveTune.placeHeaderNoiseFactor) { HazeBlurStyle {
        val panel = sheetPanel
        val end = currentHeader().toFloat().coerceAtLeast(1f) + tailPx
        backgroundColor(panel)
        blurRadius(LiveTune.placeHeaderBlurDp.dp)
        noiseFactor(LiveTune.placeHeaderNoiseFactor.coerceIn(0f, 1f))
        colorEffects(listOf(HazeColorEffect.tint(panel.copy(alpha = LiveTune.placeHeaderTintAlpha.coerceIn(0f, 1f)))))
        fallbackColorEffect(HazeColorEffect.tint(panel))
        alpha(currentScrollAlpha())
        progressive(if (progressiveEnabled) HazeProgressive.verticalGradient(
            easing = LinearEasing,
            startY = 0f, startIntensity = 1f,
            endY = end, endIntensity = 0f,
        ) else null)
        // Keep the variable-radius result intact; only feather its final low-blur edge.
        mask(Brush.verticalGradient(
            colors = listOf(Color.Black, Color.Transparent),
            startY = (end - blendPx).coerceAtLeast(0f), endY = end,
        ))
    } }
    if (needsBlur) Box(Modifier.matchParentSize()
        .layout { measurable, constraints ->
            val child = measurable.measure(constraints.offset(vertical = tailPx))
            layout(constraints.maxWidth, constraints.maxHeight) { child.placeRelative(0, 0) }
        }.clipToBounds().perfLayout("place header").drawWithContent {
            val started = System.nanoTime()
            drawContent()
            val ms = (System.nanoTime() - started) / 1e6
            if (ms >= LiveTune.slowMsgMs) DiagLog.post("perf: place header blur draw=${ms}ms size=$size")
        }.then(if (hazeState.coui != null && android.os.Build.VERSION.SDK_INT >= 33) {
            Modifier.graphicsLayer { alpha = currentScrollAlpha() }
                .progressiveTextureBlur(
                    backdrop = hazeState.coui,
                    shape = RectangleShape,
                    blurRadius = LiveTune.placeHeaderBlurDp,
                    gradient = ProgressiveBlur.Top,
                    noiseCoefficient = 0f,
                )
        } else if (hazeState.cloudy != null && android.os.Build.VERSION.SDK_INT >= 33) {
            Modifier.graphicsLayer { alpha = currentScrollAlpha() }.cloudy(
                sky = hazeState.cloudy,
                radius = with(density) { LiveTune.placeHeaderBlurDp.dp.roundToPx() },
                progressive = CloudyProgressive.TopToBottom(start = 0f, end = 1f, easing = LinearEasing),
            )
        } else if (hazeState.engine == HeaderBlurEngine.NativeCompose && hazeState.kyant != null && android.os.Build.VERSION.SDK_INT >= 33) {
            Modifier.composeBlur {
                blurRadiusSpec = BlurRadiusSpec.verticalGradient(LiveTune.placeHeaderBlurDp.dp, 0.dp)
                alpha = currentScrollAlpha()
            }.drawPlainBackdrop(backdrop = hazeState.kyant, shape = { RectangleShape }, effects = {})
        } else if (hazeState.kyant != null && android.os.Build.VERSION.SDK_INT >= 31) {
            Modifier.graphicsLayer { alpha = currentScrollAlpha() }.drawPlainBackdrop(
                backdrop = hazeState.kyant,
                shape = { RectangleShape },
                effects = { blur(LiveTune.placeHeaderBlurDp.dp.toPx()) },
            )
        } else if (hazeState.engine == HeaderBlurEngine.BlurEngine && android.os.Build.VERSION.SDK_INT >= 29) {
            Modifier.graphicsLayer { alpha = currentScrollAlpha() }.blurSurface {
                radius = LiveTune.placeHeaderBlurDp.dp
                gradient = BlurGradient.BottomToTop
            }
        } else Modifier.hazeBlur(HazeInput.Sources(hazeState.haze), style, performanceMode = mode, expandLayerBounds = true)))
    if (enabled) Box(Modifier.matchParentSize().drawBehind {
        val alpha = solidAlpha() * (1f - glass())
        if (alpha > 0f) drawRect(sheetPanel.copy(alpha = alpha))
    })
}
