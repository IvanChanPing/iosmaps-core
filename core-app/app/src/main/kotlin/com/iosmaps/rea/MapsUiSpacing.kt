package com.iosmaps.rea

/**
 * Purpose: preserve original MapsDesign spacing recovered through REA for the main screen.
 * Invocation: shared dimensions for the pending native header and floating-control layout.
 * Contract: values are original logical points, with no device-pixel conversion here. Each
 * constant comes from the named getter in MapsDesignConstants.Spacing. No guessed dimensions,
 * screen placement, feature-flag defaults, colors, or component visibility are encoded.
 * Visual: content and header controls use 16-point horizontal padding, text uses 20 points,
 * the header uses 16-point top padding, and the discrete control stack uses an 8-point gap.
 * Section-header supplementary items add 4-point horizontal insets within their own layout.
 * Verification: original getter results are retained in codex-review/evidence/rea-design-*.json.
 * These declarations do not yet alter the rendered screen; Android build and UI are unverified.
 */
internal object MapsUiSpacing {
    // contentHorizontalPadding — ev_49c3f54b3398c4344e57072a439e50cb9c47b82b19e8b665032eccd862f0d6dd
    const val contentHorizontalPaddingPoints = 16f

    // textHorizontalPadding — ev_b5eb5cce99630a49d267fb9cd838814cb4646f24785c917addbcac4f37c1732e
    const val textHorizontalPaddingPoints = 20f

    // cardHeaderTopPadding — ev_296d18879ef4e6d3179ddc7c34a91e298ecf4057da73c01a7cd66e0254c7fc73
    const val cardHeaderTopPaddingPoints = 16f

    // cardHeaderHorizontalControlPadding — ev_dbd69515db399bae3850cd93bedec552c84c0879612b83da8788e7abdd941cd7
    const val cardHeaderHorizontalControlPaddingPoints = 16f

    // discreetListRowSpacing — ev_6fdcaba8b66ef0a9350b3c1a7227c09223285006e43b6500e9831e3836ba61a0
    const val discreetListRowSpacingPoints = 8f

    // sectionHeaderHorizontalPadding — ev_fe47241384d9246410b307f146b24aabffc192b1ec877ada69169bc7763e2a13
    const val sectionHeaderHorizontalPaddingPoints = 4f
}
