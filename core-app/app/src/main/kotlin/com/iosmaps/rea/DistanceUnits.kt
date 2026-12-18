package com.iosmaps.rea

import java.text.NumberFormat
import java.util.Locale

/**
 * Purpose: one existing product unit policy for route rows, place distances, scale choice and API units.
 * Invocation: Directions, IosChrome and MapChrome; inputs remain meters until display formatting.
 * Contract: preserve the place-card US/LR/MM/GB default, not a universal locale rule or new user setting.
 * Formatters are local to each call, never shared across the route worker and UI thread. No location/I/O.
 * Visual: feet below 0.1 mile, otherwise miles; meters below 1 km, otherwise kilometers. Large units use
 * one decimal below 10, whole units thereafter. Zero stays zero; invalid measurements display a dash.
 * Verification: source and syntax review; Android locale changes and rendered acceptance pending.
 */
internal object DistanceUnits {
    fun imperial(locale: Locale = Locale.getDefault()): Boolean = locale.country in setOf("US", "LR", "MM", "GB")

    fun apiUnits(locale: Locale = Locale.getDefault()): String = if (imperial(locale)) "IMPERIAL" else "METRIC"

    fun format(meters: Double, locale: Locale = Locale.getDefault()): String {
        if (!meters.isFinite() || meters < 0) return "–"
        val useImperial = imperial(locale)
        val large = meters / if (useImperial) 1609.344 else 1000.0
        val useSmall = if (useImperial) large < 0.1 else meters < 1000.0
        val value = if (useSmall) meters / if (useImperial) 0.3048 else 1.0 else large
        val decimals = if (!useSmall && large < 10) 1 else 0
        val number = NumberFormat.getNumberInstance(locale).apply {
            isGroupingUsed = false
            minimumFractionDigits = decimals; maximumFractionDigits = decimals
        }
        val label = number.format(if (decimals == 0) kotlin.math.floor(value) else value)
        val unit = if (useImperial) { if (useSmall) "ft" else "mi" } else { if (useSmall) "m" else "km" }
        return "$label $unit"
    }
}
