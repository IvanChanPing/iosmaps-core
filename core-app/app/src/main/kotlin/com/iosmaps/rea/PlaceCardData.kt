package com.iosmaps.rea

import com.example.applemaps.map.ApplePlaceClient
import com.example.applemaps.map.Place
import com.example.applemaps.map.PlaceAttribution
import com.example.applemaps.map.Review

/**
 * PlaceCardData — iOS (Apple Maps) data for the place-card sections iosmaps-rea did not have yet, imported
 * from the GitHub iosmaps-apple-web app (user 2026-12-01: "keep Google for what we already had, only new
 * stuff gets iOS"). Header, Directions/Call/Website, Hours/Rating/Distance cells and photos stay on Google.
 * Invocation: PlaceDetailsStore.load on a background thread. Contract: ApplePlaceClient.lookupNear matches
 * the SAME place by name + distance; no match or any failure = null = the new sections stay hidden.
 * Diagnostics: DiagLog "place ios …" (auto-uploaded), including at most three bounded lookup-stage summaries.
 * A no-match line also retains lastLookup/lastHttp, selected name and coordinates for the existing diagnostics.
 * Response bodies and credentials are not logged. The canonical full-search matching guards remain unchanged.
 * Verification: shipped lookup succeeds for real Sunrise/Sunset on host; phone no-match cause remains pending.
 */
internal object PlaceCardData {
    fun load(p: PlaceResult): Place? = try {
        val log = { s: String -> DiagLog.post("place ios lookup $s") }
        val hit = p.type?.takeIf(ApplePlaceClient::isRailStation)?.let { ApplePlaceClient.stationNear(p.name, it, p.lat, p.lon, log) }
            ?: ApplePlaceClient.lookupNear(p.name, p.lat, p.lon, diagnostics = log)
        if (hit == null) DiagLog.post("place ios none name=\"${p.name}\" at=${"%.5f".format(p.lat)},${"%.5f".format(p.lon)} ${ApplePlaceClient.lastLookup} http=[${ApplePlaceClient.lastHttp}]") else hit.first.let { a ->
            DiagLog.post("place ios match dist=${hit.second.toInt()}m about=${a.description != null} week=${a.weeklyHours.size} " +
                "amen=${a.amenityDetails.size} reviews=${a.reviews.size} actions=${a.placeActions.size} airport=${a.airportDetails != null} related=${a.relatedPlaces.size} " +
                "transit=${a.transit?.let { t -> "groups=${t.groups.size} incidents=${t.incidents.size}" } ?: "none"}")
        }
        hit?.first ?: googleFallback(p)
    } catch (e: Exception) {
        DiagLog.post("place ios failed: ${e.javaClass.simpleName} ${e.message?.take(120)}"); googleFallback(p)
    }

    /** Google fallback (user 2026-12-03): when iOS has no match, fill the same sections from Google Places
     *  details so the card is never empty. Rating stays null here (Google's rating is already in the header
     *  cells); reviews/about are credited to Google. Null when Google has nothing either. */
    private fun googleFallback(p: PlaceResult): Place? = try {
        // Apple search results (item 11) have no Google id: find the matching Google place by name + coordinates first.
        val gid = if (AppleSearch.muidOf(p.id) != null) PlaceSearch.resolveGoogleId(p.name, p.lat, p.lon) else p.id
        val o = gid?.let { PlaceSearch.fetchFallback(it) }
        if (o == null) { DiagLog.post("place google fallback: no details"); null } else {
            fun str(obj: org.json.JSONObject?, k: String) = obj?.optString(k)?.takeIf { it.isNotBlank() }
            val week = o.optJSONObject("regularOpeningHours")?.optJSONArray("weekdayDescriptions")
                ?.let { a -> (0 until a.length()).mapNotNull { a.optString(it).takeIf(String::isNotBlank) } }.orEmpty()
            val revs = o.optJSONArray("reviews")?.let { a -> (0 until a.length()).mapNotNull { i ->
                val r = a.optJSONObject(i) ?: return@mapNotNull null
                val text = str(r.optJSONObject("text"), "text") ?: str(r.optJSONObject("originalText"), "text") ?: return@mapNotNull null
                Review(author = str(r.optJSONObject("authorAttribution"), "displayName") ?: "Google user", text = text,
                    rating = if (r.has("rating")) r.optInt("rating") else null,
                    authorUri = str(r.optJSONObject("authorAttribution"), "uri"),
                    relativePublishTime = str(r, "relativePublishTimeDescription"))
            } }.orEmpty()
            val about = str(o.optJSONObject("editorialSummary"), "text")
            val place = Place(
                name = str(o.optJSONObject("displayName"), "text") ?: p.name,
                category = str(o.optJSONObject("primaryTypeDisplayName"), "text") ?: p.type.orEmpty(),
                locality = "", address = str(o, "formattedAddress") ?: p.address.orEmpty(), lat = p.lat, lon = p.lon,
                phone = str(o, "nationalPhoneNumber"), website = str(o, "websiteUri"), weeklyHours = week,
                description = about, aboutAttribution = about?.let { PlaceAttribution("Google") },
                reviews = revs, ratingSource = if (revs.isNotEmpty()) "Google" else null,
            )
            DiagLog.post("place google fallback week=${week.size} about=${about != null} reviews=${revs.size}")
            if (week.isEmpty() && about == null && revs.isEmpty() && place.address.isBlank()) null else place
        }
    } catch (e: Exception) {
        DiagLog.post("place google fallback failed: ${e.javaClass.simpleName} ${e.message?.take(120)}"); null
    }
}
