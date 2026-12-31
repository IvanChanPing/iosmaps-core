package com.iosmaps.rea

/**
 * LiveTune — the 2D/3D button's settings, held in the app (user 2026-11-30: "I wanted to flip the settings",
 * no server). Tapping the 2D/3D glass circle (MapChrome.PitchButton → MainActivity.onPitchTap → applyPitch)
 * flips the view at once using these values; nothing is fetched or polled.
 *  - pitchTiltDeg — camera tilt for "3D" (Google Maps-style tilted flat map; 2D = 0).
 *  - pitchMinZoom — "3D" also zooms in to at least this level; 0 = never change the zoom.
 *  - pitchAnimMs  — length of the tilt animation (0 = jump).
 *  - buildings3d  — Google's raised 3D building blocks on/off (false = flat footprints only, like Google Maps).
 * Each tap logs "pitch tap ..." to DiagLog (imelog/iosmaps-map). Changing a value here needs one rebuild.
 */
object LiveTune {
    var pitchTiltDeg = 45f
    var pitchMinZoom = 0f
    var pitchAnimMs = 400
    var buildings3d = false
    // Directions preview only: first-repository line/label timings and thin route geometry.
    // Purpose/Invocation: RouteLineMotion + MainActivity.drawRoutes; no guidance/car-card changes.
    // Contract: nonnegative durations, DP widths; source tuning matches this object's existing policy.
    // Verification: reference source and SDK contract, rendered result pending.
    var routeRevealMs = 650L
    // Place selection / search results: camera fly duration (user 2026-12-01 "easing when map jumps to a new selected spot").
    // Was the SDK default; the SDK animates with its own ease-in-out curve over this duration.
    var placeFlyMs = 900
    // Far place fly (user 2026-12-04 "smoothly show it's scrolling all the way to London"): van Wijk & Nuij 2003
    // zoom-out / pan / zoom-in flight, same math + defaults as MapLibre flyTo (camera.ts 4.7.0: curve 1.42, speed 1.2,
    // easing cubic-bezier(0.25,0.1,0.25,1)). Used when the target is farther than placeFlyArcMinKm; else placeFlyMs ease.
    var placeFlyArc = true
    var placeFlyArcMinKm = 50f
    var placeFlyCurve = 1.42f
    var placeFlySpeed = 1.2f
    var placeFlyMinMs = 900L
    var placeFlyMaxMs = 6000L
    // Fit-route flight (user 2026-12-04 "blank tiles on the way", 10 s too slow): zoom out until the whole route fits the
    // short screen side x placeFlyFitMargin, pan only while (nearly) that far out, then zoom in. Google Maps SDK has no tile
    // preload API, so the cruise reuses the few world-level tiles already on screen instead of streaming new ones.
    var placeFlyFitRoute = true
    var placeFlyFitMargin = 1.3f
    var placeFlyPanStart = 0.75f // pan starts at this fraction of the zoom-out phase
    var placeFlyPanEnd = 0.25f   // pan ends at this fraction of the zoom-in phase
    // Directions card height change between modes (Add Stop / Now-Avoid rows are Drive-only, elevation arrives later):
    // glide instead of snap (user 2026-12-01 "fix direction rebuilding when I switch car vs bike"); 0 = snap.
    var dirResizeMs = 260
    // Map re-fit waits until the card bounds stop changing for this long (was: re-fit on every intermediate height).
    var dirBoundsSettleMs = 120L
    // Exit nav (X): one camera move from the trip view to the route overview (tilt/bearing 0); Google UI teardown runs after it.
    var exitFitMs = 650
    // Enter nav (GO): turn card + bottom sheet/buttons fade in instead of popping (user 2026-12-04 "things pop in").
    // iOS ModeTransitionController.transitionDuration = 0.45 s, alpha 0 -> 1 (REA Maps 24B156, ev claude-navpop-mode*). 0 = no fade.
    var navEnterFadeMs = 450L
    // Nav night mode from the light sensor: night below navNightLux, day above navDayLux, change must hold navNightHoldMs.
    var navNightLux = 10f
    var navDayLux = 40f
    var navNightHoldMs = 3000L
    // Purpose/Invocation: continuous browse-idle window before MainActivity requests Navigator warm-up.
    // Contract: search/IME/sheet drag/settle/fling/camera motion restart the window; SDK calls stay main.
    // Verification: source/PSI; acquisition and SDK callbacks emit perf: durations for phone acceptance.
    var navPrewarmIdleMs = 1200L
    // AppTrace (in-app system trace, Android 15+): length of each trace, its buffer, and whether to start the next one right after.
    var appTraceMs = 60_000
    var appTraceKb = 32_768
    var appTraceChain = true
    // MethodTrace (Java method sampling, MethodTrace.kt): capture length, sampling interval, ART buffer size.
    // 0 = off (default). ART samples by suspending EVERY Java thread each interval (art/runtime/trace.cc RunSamplingThread:
    // ScopedSuspendAll); measured on the phone 2026-12-01: ~1.05 ms per sample at 1 ms interval = app frozen ~half the time.
    var methodTraceMs = 0L
    var methodTraceIntervalUs = 1000
    var methodTraceBufMb = 32
    var routeLabelFadeMs = 300L
    var routeStrokeDp = 5.8f
    var routeCasingDp = 8.5f
    // Main-thread message timer (FrameTrace.startAlways): log every main-Looper message that runs this long or longer.
    var slowMsgMs = 8.0
    // DBG/jankstats: JankStats replaces the hand-rolled FrameMetrics listener; multiplier 1.0 = any frame past one refresh
    // period counts (library default 2.0). mainMsgLog=false: Looper.setMessageLogging builds two Strings for EVERY main-thread
    // message (AOSP Looper.loopOnce, ">>>>> Dispatching to " + msg.target ...), so it is off unless asked for.
    // Sheet height once search results arrive (user 2026-12-05: "list should go to middle or close after search, whichever iOS does";
    // VERIFIED iOS 2026-12-05 via REA Maps 24B156: keyboard Search -> SearchViewController textFieldShouldReturn 0x100573368 ->
    // sendSearchRequest 0x10056ee4c -> endEditing 0x10011c9e0: resignFirstResponder, then if containerStyle==1 (phone card)
    // cardPresentationController wantsLayout:2 = MediumLayoutDetentIdentifier): "medium" | "small" | "stay".
    var searchResultsDetent = "medium"
    var jankStats = true
    var jankMultiplier = 1.0f
    var mainMsgLog = false
    // ADPF CPU performance hint for UI thread + RenderThread (PerfHint.kt, user 2026-12-05 "fast but no unnecessary battery drain").
    var adpfHint = true
    // Home card outline: true = simple round rect extended below the screen (fast clip/shadow); false = old top-only RoundedCornerShape.
    var homeCardSimpleOutline = true
    /** Home card bottom corners = top corners at every height (iOS sim screenshots 2026-12-05). false = square/shrinking bottom. */
    var homeCardRoundBottom = true
    // Purpose/Invocation: HomeCardFrame uses the same grabber clearance for moving shell and destination body.
    // Contract/Visual: preserve the existing 9dp maximum; no text scale. Verification: source/PSI, device pending.
    var cardHeadroomDp = 9f
    // Place card iOS sections (ApplePlaceCard.kt, copied from iosmaps-apple-web 2026-12-01). One rebuild per change.
    var platterCorner = 16f           // dp, platter + review card corners
    var platterPad = 20f              // dp, padding inside a platter
    var platterAlpha = 1.0f           // platter white fill alpha
    var markMyLocation = true         // resting-sheet footer "Mark My Location" (drops a Marked Location card)
    // Purpose/Invocation: retained marked pin in ResultPinMotion and MarkedLocationBody card spacing.
    // Contract: source tuning follows existing LiveTune policy; no new renderer or animation.
    // Visual: smaller red balloon with white centre dot, distinct from search badges/selected pushpin.
    // Verification: source/PSI; rendered dimensions/colors pending device acceptance.
    var markedPinDiameterDp = 38f
    var markedPinStemDp = 11f
    var markedPinForeground = 0xFFFFFFFF.toInt()
    var markedPinDotRatio = 0.30f
    var markedCardGapDp = 10f
    var profileSheetCornerDp = 44f    // profile sheet corner (matched by eye to the iOS sim screenshot)
    var profileOpenMs = 350           // profile sheet rises from below (iOS sim frames 2026-12-06)
    var profileCloseMs = 250          // profile sheet / page sheet slides back down
    var profilePageMs = 350           // Preferences/Places/... page sheet rises over the profile sheet
    var profileDimAlpha = 0.2f        // map dim behind the profile sheet (iOS frames: 237 -> 191)
    var searchTip = true              // focused search: "Search The Way You Talk" tip card (iOS sim 2026-12-05)
    var suggestedPlaces = true        // focused search: Suggested Places (Places searchNearby, popular food nearby)
    var suggestedCount = 6            // how many suggested places (2 per swipe page)
    var suggestedCardCornerDp = 26f   // tip + suggested card corner (matched by eye to the iOS screenshot)
    var placeGlass = true             // the map blurred behind the place card (owner 2026-12-31); drawn by the map itself (MapGlass.kt)
    var placeGlassFill = 0.6f         // the card's colour over that blur: as the trip screen's tray and buttons
    var dirOverCard = true            // Directions sheet stacked over the still-visible place card (iOS sim 2026-12-05)
    var cardTopHalo = true            // iOS soft grey glow around the sheet's top edge (sim 2026-12-05), Android 9+
    var cardHaloBlurDp = 9f           // its blur radius (iOS band ~7-10 pt)
    var cardHaloAlpha = 0.18f         // its darkness (guess from the screenshot; tune on the phone)
    // Cached halo pixels retain exact radii; guard spans cover blur support before straight-edge stretching.
    var cardHaloCacheEntries = 4
    var cardHaloGuardBlurs = 3f
    var perfDrawSampleFrames = 120
    var photoMoreTile = true          // "More" tile at the end of the place photo row -> PhotoGrid (user 2026-12-05)
    var photoMoreTileWidth = 0.6f     // More tile width as a fraction of the photo height (look not captured, placeholder)
    var photoGridGapDp = 2f           // iOS photo feed gap (sim tree: 132 pt tiles at 134 pt pitch)
    var photoGridHeroRatio = 0.995f   // hero height / screen width (sim tree: 402x400)
    var photoGridFadeDp = 209f        // white fade over the hero behind the header (sim AdditionalDimmingOverlay 208.8 pt)
    var restingFooter = true          // resting sheet bottom: Share My Location + Terms (sim 2026-12-05)
    var placeBottomButtons = true     // place card bottom: Pin + Claim This Place (sim 2026-12-05)
    var claimButton = true            // Claim This Place (shown only when the place has a phone number)
    var gridButtonHeightDp = 52f      // iOS GridButton row height
    var boldSuggestionMatches = true  // typed letters bold in search suggestions (iOS sim "cof")
    var searchChipHeightDp = 44f      // focused-search category chip height (iOS sim tree 44 pt)
    var gridButtonIconDp = 22f        // its leading icon size
    var searchHerePill = true        // "Search here" pill after panning away from results (user 2026-12-05)
    var searchAreaAuto = true        // re-run for the visible area when the pan ends (user 2026-12-05 "do refresh the results automatically"); pill shows only while panning
    var placeBackDetent = "small"     // sheet height after place X -> results: small (search bar only) | medium | stay
    var placeXBack = true             // place X returns to the search results it came from (home if opened directly)
    var iosRestingSheet = true        // resting search sheet = Places tiles + Your Guides; recents only after field tap (iOS)
    var placeTileDp = 83f             // Places tile circle, dp (iOS PinnedTile 83x83 pt, sim 02_main tree)
    // PlaceSetupSheet ("Set up Home"/"Set up Work"/"Add Pin", iOS sim 2026-12-06 native-home-open frames 105-107):
    // 63 % of the rise at +0.213 s, full by +0.85 s (recording gap) -> 450 ms is an approximation.
    var placeSetupOpenMs = 450
    var placeSetupCloseMs = 300
    var searchContentFadeMs = 200 // Places page <-> search suggestions crossfade (MainScreen searchContentFade); 0 = instant swap
    // TransitDepartures.kt (station card Departures + line sheet + Advisories), sizes from sim captures simrc-2381/2397/2403
    var transitBoxGap = 10f; var transitBoxPadH = 16f; var transitBoxPadV = 14f; var transitBadgeDp = 20f
    var transitHeaderSize = 17f; var transitRowSize = 17f; var transitRowGap = 12f; var transitLiveDp = 13f; var transitCreditSize = 13f
    var transitSheetCorner = 38f; var transitSheetOpenMs = 350; var transitSheetCloseMs = 250
    // AirportCategoryGrid (ApplePlaceCard.kt): iOS airport card round icons, measured on sim simrc-3001 (3x):
    // circle 40 pt, columns 92.6 pt apart (first centre 61.7 pt), rows 71.2 pt apart. airportGrid=false = old Directory chips.
    var airportGrid = true; var airportGridCircleDp = 40f; var airportGridRowPitchDp = 71f; var airportGridSidePadDp = 15f
    var airportGridLabelSize = 13f; var airportGridLabelGapDp = 6f
    // AirportCategorySheet ("Terminals at JFK"): off until the iOS venue list source exists (else it would sit on Loading…).
    // Compact top at 56 % of the screen (frame C), rows 100 pt, 64 pt photos, title 22 pt bold (simrc-4062/4083/4034).
    var airportSheet = true; var airportSheetCompactFrac = 0.44f; var airportSheetTopGapDp = 54f
    var airportSheetOpenMs = 350; var airportSheetCloseMs = 250; var airportSheetTitleSize = 22f
    var airportRowPitchDp = 100f; var airportThumbDp = 64f; var airportRowNameSize = 17f; var airportRowSubSize = 15f
    var airportIndexMinRows = 20
    var airportSheetTopCornerDp = 38f   // iOS category card TOP corners: 38 pt circle fit (rms 2 px) on the 1206x2622 sim frame, session3 C_terminals_tap +1.5 s
    var airportSheetInsetDp = 8f; var airportSheetCornerDp = 54f   // iOS category card floats 8 pt in from sides+bottom; corner 54 pt = circle fit on the full-res 1206x2622 sim frame (session3, C_terminals_tap +1.5 s)
    var indoorMaps = true   // Google SDK indoor floor plans + iOS-style floor button (MapChrome FloorButton)
    var indoorPlaceZoom = 18f   // camera zoom for places opened from an airport list (indoor plans need a close zoom)
    var placeSetupDimAlpha = 0.2f     // map dim behind the sheet (same as profile sheet; not measured)
    var placeSetupCornerDp = 38f      // sheet corner, by eye from frame-0107
    var placeSetupTopGapDp = 11f      // sheet top below the status bar (frame-0107: 73 pt from screen top)
    var placeSetupDoneDp = 43f        // round blue Done check (frame-0107: 129 px @3x)
    // PlacesRow/Tile: existing geometry/colors exposed for saved-name subtitles and native long-press actions.
    // Source/parser checked; device appearance awaits an authorized build. No new animation.
    var placeTileGapDp = 8f
    var placeTileLabelGapDp = 6f
    var placeTileTextSp = 13f
    var placeTileIconScale = 0.48f
    var placeTileBadgeScale = 0.55f
    var placeTileFillArgb = 0xFFD9E9FB
    var placeTileBlueArgb = 0xFF0A84FF
    var orderInTopRow = true          // Apple ORDER action as the 4th top button (iOS), not in the lower actions row
    // Purpose/Invocation: source tuning for HomeCard's content-blurred pinned place header.
    // Contract: existing local/rebuild policy; tail affects decoration only, never header/list geometry.
    // Visual: existing card surface at rest, captured colors with a soft blur on scroll; text is unchanged.
    // Verification: Haze 2.2.0 contracts and Kotlin syntax; appearance/performance require a device run.
    var placeHeaderLightOverPhotos = false // existing title-colour policy; blur-only correction leaves it unchanged
    var placeHeaderSolidAtRest = false // optional legacy cover; user rejected a separate solid-white header
    var placeHeaderSolidFadeDp = 24f  // scroll distance for blur reveal and optional legacy cover fade
    var placeBlurHeader = true        // place body scrolls behind content blur (Haze, Android 12+; opaque fallback below)
    var placeHeaderBlurDp = 16f       // softer header radius after COUI/Haze video review; same progressive bounds
    var placeHeaderTintAlpha = 0f     // no painted wash; opaque input backing still prevents sharp-source leakage
    var placeHeaderEdgeFadeDp = 32f  // decorative tail below measured header; zero disables the tail
    var placeHeaderEdgeBlendDp = 8f  // final edge-opacity feather only; blur strength ramps through the entire surface
    var placeHeaderProgressive = true // continuously increasing strength from bottom to top in both card modes
    var placeHeaderProgressiveOn12 = true // API 31-32 uses full-resolution layered progressive blur, not a uniform masked bar
    var placeHeaderNoiseFactor = 0f  // clean frost without inherited grain
    var placeHeaderBlurQuality = 0.5f // Haze Fixed quality; API 31-32 progressive opt-in forces Quality
    var placeLargeTitle = false       // full-open place card: big title + "Category · Area ›" under Share/X (iOS). OFF: user 2026-12-05 "only 1 header" (two titles showed at once)
    var placeLargeTitleSize = 24f     // its size, sp (iOS ~17 -> ~22 pt grow, sim DETAILS; user screenshot frame 2)
    var directionsEta = true          // place-card Directions button shows the drive time (one Routes call per place open)
    var iosSectionOrder = true        // place-card sections in iOS order (About..Also here, then Hours, Details)
    var acceptsCell = true            // info-row "Accepts" cell with Apple Pay logo when Apple lists Apple Pay
    var acceptsLogoDp = 16f           // its logo height, dp
    var appleRatingCell = true        // info-row rating = Apple "N Ratings 👍 %" when available (else Google ★)
    var distanceRouteGlyph = true     // iOS route glyph (dot~curve~dot) before the place-card Distance value
    var distanceGlyphDp = 13f         // its size, dp
    var platterTileAlpha = 1f         // light-mode section tile white alpha (iOS solid white; was 0.7)
    var tileCorner = 26f              // white section tiles (reviews, ratings box, also-here): iOS sim 15_place_ggbridge_expanded3 measured ~26pt (was 16)
    var platterBoxes = false          // false = iOS 26 look: sections sit on the card, no white boxes (user screenshots 2026-12-04)
    // Look Around open/close speed (user 2026-12-04 "flag to switch back, I liked the other speed"):
    // false = previous 380/320 ms expo-out (default); true = iOS LookAroundContainerViewController 0.45 s easeInEaseOut (REA).
    var lookAroundIosTiming = false
    // Search look (user 2026-12-04 "put the new search in a flag"): true = iOS 26 icons — Find Nearby as chips with coloured
    // category glyphs above Recents, rows with round coloured badges (grey query, orange place); false = previous grey glyph rows.
    var iosSearchLook = true
    // Map Modes tile selection (user 2026-12-04 "button anim"): true = iOS instant 2pt blue border / hairline (REA: no animation);
    // false = previous teal outer ring fading in over 200 ms + white rim.
    var iosModeTileBorder = true
    var favouriteMapStars = true // gold star badge on the map for each favourite place (user 2026-12-05)
    var favouriteMarkerDp = 23f // its size, dp
    var homeWorkMarkerDp = 16f // saved Home/Work map icon, dp: as large as a place's icon in Apple Maps (47 px at 3x, 2026-12-28)
    var homeWorkDotZoom = 13.6f; var homeWorkIconZoom = 15f // from here a dot / the icon (Apple 14.6 and 16, its zoom = ours + 1)
    var resultMarkerDp = 23f // unselected search-result map marker (reference collapsed balloon 23/59); selected = full balloon
    // Selected-place iOS balloon (ResultPinMotion.selectedArt): name label size/wrap width under the pin, white rim scale.
    var selectedPinLabelSp = 13f
    var selectedPinLabelMaxDp = 130f
    var selectedPinRingRatio = 1.14f
    // Native publication budget; bitmap pixels are ready before the first batch, SDK work stays main.
    var pinPublishPerFrame = 4
    var searchBadgeDp = 25f // search row badge (iOS close-up ratio 0.47 x row pitch; was 30)
    var modeTileInsetMs = 200 // selected-tile inset tween (timing not measurable from the iOS clip)
    var modeTileSelInset = 4.5f // dp: selected picture inset inside the 2dp blue ring (measured from iOS video frames)
    // In-sheet place card swap (user 2026-12-04 "lack of ani"; same sheet, so no slide-over): true = content
    // crossfade inside the sheet; false = previous instant swap. Separate-card mode keeps its own slide.
    var placeSwapFade = true
    var placeSwapInMs = 250
    var placeSwapOutMs = 200
    var platterTitleSize = 20f        // sp, "About" / "Ratings & Reviews": iOS _MUPlaceSectionHeaderFont = Title3 (20 pt) Semibold (REA MapsUI, ev card2-sechdr-font)
    var placeTitleSize = 20f          // sp, place header name: iOS Title3 Bold at collapsed (REA MapsUI MUPlaceHeaderView)
    var platterLabelSize = 14f        // sp, grey "Hours" / "Address" labels and day names
    var platterBodySize = 17f         // sp, platter text
    var platterHoursSize = 15f        // sp, weekly hours times
    var platterAmPmSize = 13f         // sp, smaller AM/PM
    var platterDayWidth = 90f         // dp, day-name column
    var platterAboutLines = 5         // About lines before "More"
    var platterAboutLineHeight = 22f  // sp
    var platterCreditSize = 15f       // sp, "More on …"
    var reviewCardWidth = 240f        // dp
    var reviewCardHeight = 158f       // dp
    var reviewTextSize = 15f          // sp
    var reviewStarSize = 12f          // sp
    var platterSideMargin = 20f       // dp, white box inset from the card edges (consumer-nav 20dp)
    var ratingTitleSize = 20f         // sp, "Overall" / "Customer Service" row titles (consumer-nav RatingRow)
    var ratingRowPadV = 12f           // dp, space above/below each Ratings row
}
