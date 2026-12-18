package com.iosmaps.rea

import android.content.Context
import android.os.Build
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import com.skydoves.cloudy.Sky
import com.skydoves.cloudy.rememberSky
import com.skydoves.cloudy.sky
import com.kyant.backdrop.backdrops.LayerBackdrop as KyantLayerBackdrop
import com.kyant.backdrop.backdrops.layerBackdrop as kyantLayerBackdrop
import com.kyant.backdrop.backdrops.rememberLayerBackdrop as rememberKyantLayerBackdrop
import dev.chrisbanes.haze.HazeState
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import io.github.suqi8.coui.kmp.blur.LayerBackdrop
import io.github.suqi8.coui.kmp.blur.layerBackdrop
import io.github.suqi8.coui.kmp.blur.rememberLayerBackdrop

internal enum class HeaderBlurEngine(val label: String, val minSdk: Int) {
    Haze("Haze", 26), Coui("COUI", 33), Cloudy("Cloudy · fade", 33),
    Kyant("Kyant · uniform", 31), BlurEngine("Blur Engine · fade", 29), NativeCompose("Native Compose", 33);
    val available: Boolean get() = Build.VERSION.SDK_INT >= minSdk
}

internal enum class PhotoBackdropEngine(val label: String, val minSdk: Int) {
    BlurCmp("blur-cmp", 26), NativeWindow("Native window", 31);
    val available: Boolean get() = Build.VERSION.SDK_INT >= minSdk
}

/** Purpose: independent, persisted A/B choices for the header and photo backdrop.
 * Invocation: MainActivity loads before composition; Profile > Preferences changes the choices.
 * Contract: main-thread Compose state and the app's existing SharedPreferences/apply convention.
 * Unknown stored engine names select Haze. Each engine is gated by its actual rendering API floor.
 * Labels distinguish alpha-fade and uniform implementations rather than implying variable-radius parity.
 * Photo Off takes the original Dialog route, without a blur-cmp renderer or capture loop.
 * Visual: Haze/COUI radio rows and a separate photo-background switch; no header geometry changes.
 * Verification: source/API checks; release and real-device comparison are required separately. */
internal object BlurPreferences {
    var header by mutableStateOf(HeaderBlurEngine.Haze); private set
    var photoBackdrop by mutableStateOf(false); private set
    var photoEngine by mutableStateOf(PhotoBackdropEngine.BlurCmp); private set

    fun load(context: Context) {
        val prefs = context.getSharedPreferences("blur_comparison", Context.MODE_PRIVATE)
        val saved = prefs.getString("header", null)
        header = HeaderBlurEngine.entries.firstOrNull { it.name == saved }
            ?.takeIf { it.available } ?: HeaderBlurEngine.Haze
        photoBackdrop = prefs.getBoolean("photo_backdrop", false)
        photoEngine = PhotoBackdropEngine.entries.firstOrNull { it.name == prefs.getString("photo_engine", null) }
            ?.takeIf { it.available } ?: PhotoBackdropEngine.BlurCmp
    }

    fun selectHeader(context: Context, engine: HeaderBlurEngine) {
        if (!engine.available) return
        header = engine
        context.getSharedPreferences("blur_comparison", Context.MODE_PRIVATE)
            .edit().putString("header", engine.name).apply()
    }

    fun setPhotoBackdrop(context: Context, enabled: Boolean) {
        photoBackdrop = enabled
        context.getSharedPreferences("blur_comparison", Context.MODE_PRIVATE)
            .edit().putBoolean("photo_backdrop", enabled).apply()
    }

    fun selectPhotoEngine(context: Context, engine: PhotoBackdropEngine) {
        if (!engine.available) return
        photoEngine = engine
        context.getSharedPreferences("blur_comparison", Context.MODE_PRIVATE)
            .edit().putString("photo_engine", engine.name).apply()
    }
}

/** Purpose/Invocation: per-card capture ownership shared by the list and its pinned header.
 * Contract: only the selected source modifier records pixels; captured layers are composition
 * owned and released on switching away. Cloudy refreshes on place/photo/theme publications as well
 * as its library-managed scrolling; its observer does not read its own invalidation counter.
 * Blur Engine captures its own window, so it adds no second source recorder here.
 * Visual: both renderers sample the same list underlap, with an opaque backing and sharp controls.
 * Verification: both card callers must use headerBlurSource and pass this same instance to the header. */
internal class HeaderBlurSources(
    val engine: HeaderBlurEngine,
    val haze: HazeState,
    val coui: LayerBackdrop?,
    val cloudy: Sky?,
    val kyant: KyantLayerBackdrop?,
)

@Composable
internal fun rememberHeaderBlurSources(): HeaderBlurSources {
    val haze = rememberHazeState()
    val engine = BlurPreferences.header.takeIf { it.available } ?: HeaderBlurEngine.Haze
    val coui = if (engine == HeaderBlurEngine.Coui && Build.VERSION.SDK_INT >= 33) {
        rememberLayerBackdrop { drawRect(MapsAppearance.panel); drawContent() }
    } else null
    val cloudy = if (engine == HeaderBlurEngine.Cloudy && Build.VERSION.SDK_INT >= 33) rememberSky() else null
    // Native Compose reuses this source recorder only; its blur runs through platform BlurRadiusSpec.
    val kyant = if ((engine == HeaderBlurEngine.Kyant || engine == HeaderBlurEngine.NativeCompose) && Build.VERSION.SDK_INT >= 31) {
        rememberKyantLayerBackdrop { drawRect(MapsAppearance.panel); drawContent() }
    } else null
    LaunchedEffect(cloudy) {
        if (cloudy != null) snapshotFlow {
            listOf(PlaceDetailsStore.forId, PlaceDetailsStore.details, PlaceDetailsStore.ios,
                PlaceDetailsStore.state, PlaceDetailsStore.iosState, PlaceDetailsStore.photos.toList(), MapsAppearance.night)
        }.collect { cloudy.invalidate() }
    }
    return remember(engine, haze, coui, cloudy, kyant) { HeaderBlurSources(engine, haze, coui, cloudy, kyant) }
}

@Composable
internal fun Modifier.headerBlurSource(sources: HeaderBlurSources): Modifier = when {
    sources.coui != null && Build.VERSION.SDK_INT >= 33 -> layerBackdrop(sources.coui)
    sources.cloudy != null && Build.VERSION.SDK_INT >= 33 -> sky(sources.cloudy)
    sources.kyant != null && Build.VERSION.SDK_INT >= 31 -> kyantLayerBackdrop(sources.kyant)
    sources.engine == HeaderBlurEngine.BlurEngine && Build.VERSION.SDK_INT >= 29 -> this
    else -> hazeSource(sources.haze)
}
