package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.ui.text.ExperimentalTextApi
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontVariation
import androidx.compose.ui.text.font.FontWeight

/**
 * Purpose: use the recovered iOS system font consistently throughout the main screen.
 * Invocation: each existing MainScreen TextStyle selects this family; no text, sizes or routes change.
 * Contract: sf_ui_original.ttf is the unchanged SFUI.ttf from iOS24B156 system resources,
 * SHA256 c90833e656f07657d970145962608d3f96d8ac69287ca536daab17f38d614e00.
 * minSdk26 supports variable fonts. Regular/semibold use explicit weight axes; opsz17 is the
 * recovered font's minimum optical size, selected for this prototype's small text. Width/grade
 * remain at their original defaults. This is a presentation choice, not UIKit metric equivalence.
 * Visual: search text, headings, empty-state text, Add label and map-mode labels share the original
 * letterforms; semibold headings select a real variation rather than relying on synthetic bold.
 * Verification: 12 actual UI labels rendered at both weights through host FreeType. The earlier
 * strict head-table checksum discrepancy remains recorded; no font bytes/checksums were rewritten.
 * Android font loading, text shaping and appearance remain unverified without an authorized build.
 */
@OptIn(ExperimentalTextApi::class)
internal object MapsTypography {
    val family = FontFamily(
        Font(
            R.font.sf_ui_original,
            weight = FontWeight.Normal,
            variationSettings = FontVariation.Settings(
                FontVariation.weight(400),
                FontVariation.Setting("opsz", 17f),
            ),
        ),
        Font(
            R.font.sf_ui_original,
            weight = FontWeight.Medium,
            variationSettings = FontVariation.Settings(
                FontVariation.weight(500),
                FontVariation.Setting("opsz", 17f),
            ),
        ),
        Font(
            R.font.sf_ui_original,
            weight = FontWeight.SemiBold,
            variationSettings = FontVariation.Settings(
                FontVariation.weight(600),
                FontVariation.Setting("opsz", 17f),
            ),
        ),
    )
}
