package com.iosmaps.rea

import android.content.Context
import android.content.res.Configuration
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.Color

internal enum class AppearanceMode(val label: String) { Night("Night"), Day("Day"), Auto("Auto") }

/** Purpose: one persisted appearance choice for profile menu, map, navigation and shared chrome.
 * Invocation: MainActivity loads/observes; profile selection persists; SDK/sensor updates Auto navigation.
 * Contract: main-thread Compose state; manual choices override automatic readings. Auto browses with system
 * appearance and retains ambient-light navigation. Palette is an app design, not an asserted original iOS palette.
 * Visual: dark neutral panels/light text at night, existing light panels/dark text by day.
 * Verification: Kotlin syntax and API/source review; runtime persistence and UI pending an authorized build. */
internal object MapsAppearance {
    var mode by mutableStateOf(AppearanceMode.Auto); private set
    var systemNight by mutableStateOf(false); private set
    var navigationNight by mutableStateOf<Boolean?>(null)
    val night: Boolean get() = when (mode) {
        AppearanceMode.Night -> true
        AppearanceMode.Day -> false
        AppearanceMode.Auto -> navigationNight ?: systemNight
    }
    val foreground: Color get() = if (night) Color.White else Color.Black
    val panel: Color get() = if (night) Color(0xFF1C1C1E) else Color.White
    val secondary: Color get() = if (night) Color(0xFFAEAEB2) else Color(0xFF6E6E73)
    val divider: Color get() = foreground.copy(alpha = 0.12f)

    fun load(context: Context) {
        val saved = context.getSharedPreferences("maps_appearance", Context.MODE_PRIVATE).getString("mode", null)
        mode = AppearanceMode.entries.firstOrNull { it.name == saved } ?: AppearanceMode.Auto
        configurationChanged(context.resources.configuration)
    }

    fun configurationChanged(config: Configuration) {
        systemNight = config.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
    }

    fun select(context: Context, selected: AppearanceMode) {
        mode = selected
        context.getSharedPreferences("maps_appearance", Context.MODE_PRIVATE).edit().putString("mode", selected.name).apply()
        DiagLog.post("appearance selected=${selected.name}")
    }
}

