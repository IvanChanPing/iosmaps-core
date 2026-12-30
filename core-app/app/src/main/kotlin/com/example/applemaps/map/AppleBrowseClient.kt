package com.example.applemaps.map

import org.json.JSONArray
import org.json.JSONObject

data class AppleBrowsePlace(val id: String, val place: Place, val note: String? = null)
data class AppleCategoryResults(val title: String, val places: List<AppleBrowsePlace>)

/**
 * Purpose: reuse the working iosmaps-apple-web full-search client for rich place-card data.
 * Invocation: ApplePlaceClient.lookupNear, on the existing PlaceCardData worker.
 * Contract: transport is IosPlaceSearch, whose results use the website's JSON shape, so parsing is unchanged;
 * retain the complete source Place instead of refetching an autocomplete suggestion.
 * No home-feed/Guide functionality or additional dependency is imported.
 * Verification: canonical web client and real Sunrise/Sunset response return hours/About/amenities;
 * Google SDK integration still requires Android compilation and phone UI acceptance.
 */
internal object AppleBrowseClient {
    /** Rich place search through the iPhone Maps server (IosPlaceSearch; the website search needs a browser cookie since 2026-12).
     * Invocation: lookupNear worker. Contract: valid coordinates; transport/server failures throw. */
    fun category(query: String, lat: Double, lon: Double): AppleCategoryResults? {
        if (query.isBlank() || lat !in -90.0..90.0 || lon !in -180.0..180.0) return null
        return AppleCategoryResults(query, IosPlaceSearch.search(query, lat, lon).mapNotNull(::parsePlace))
    }

    /** Purpose: carry each rich source Place together with its original Apple identity.
     * Invocation: category response parsing. Contract: require finite in-range coordinates
     * and a source name; no invented sections. Verification: canonical web implementation. */
    internal fun parsePlace(raw: JSONObject): AppleBrowsePlace? {
        val components = linkedMapOf<String, JSONObject>()
        raw.optJSONArray("component")?.let { array ->
            for (index in 0 until array.length()) {
                val component = array.optJSONObject(index) ?: continue
                component.optString("type").takeIf(String::isNotBlank)
                    ?.let { components.putIfAbsent(it, component) }
            }
        }
        fun value(type: String): JSONObject? =
            components[type]?.optJSONArray("value")?.optJSONObject(0)
        val entity = value("COMPONENT_TYPE_ENTITY")?.optJSONObject("entity") ?: return null
        val mapsId = raw.optJSONObject("mapsId")?.optJSONObject("shardedId")
        val center = mapsId?.optJSONObject("center")
        val lat = center?.optDouble("lat", Double.NaN) ?: Double.NaN
        val lon = center?.optDouble("lng", Double.NaN) ?: Double.NaN
        if (!lat.isFinite() || !lon.isFinite() || lat !in -90.0..90.0 || lon !in -180.0..180.0) return null
        val snippet = value("COMPONENT_TYPE_RESULT_SNIPPET")?.optJSONObject("resultSnippet")
        val address = value("COMPONENT_TYPE_ADDRESS_OBJECT")?.optJSONObject("addressObject")
        val name = firstString(entity.opt("name")) ?: snippet?.optString("name")?.ifBlank { null } ?: return null
        val categories = entity.optJSONArray("localizedCategory")
        var broadCategory: String? = null
        var specificCategory: String? = null
        if (categories != null) for (index in 0 until categories.length()) {
            val category = categories.optJSONObject(index) ?: continue
            val text = firstString(category.opt("localizedName")) ?: continue
            if (broadCategory == null) broadCategory = text
            if (category.optInt("level") > 1 && specificCategory == null) specificCategory = text
        }
        val formatted = address?.optJSONArray("formattedAddressLines")
        val addressText = if (formatted == null) "" else (0 until formatted.length())
            .mapNotNull { formatted.optString(it).takeIf(String::isNotBlank) }.joinToString(", ")
        val id = mapsId?.optString("placeId").orEmpty().ifBlank { raw.optString("muid") }.ifBlank {
            mapsId?.optString("muid").orEmpty()
        }.ifBlank { "coordinate:$lat,$lon" }
        return AppleBrowsePlace(
            id = id,
            // Purpose: retain every rich field already supplied by Apple search, instead of discarding
            // photos/hours/ratings and immediately fetching the same place again. Invocation: category.
            // Contract: exact opaque placeId above, same parser as place pages. Verification: live response.
            place = ApplePlaceClient.parseRawPlace(name, lat, lon, raw),
        )
    }

    /** Purpose: read Apple's localized string variants. Invocation: source parsing.
     * Contract: strings, arrays and named objects only; absent values remain null.
     * Verification: unchanged canonical helper used by the live web response. */
    private fun firstString(value: Any?): String? = when (value) {
        is String -> value.takeIf(String::isNotBlank)
        is JSONArray -> (0 until value.length()).asSequence()
            .mapNotNull { firstString(value.opt(it)) }.firstOrNull()
        is JSONObject -> value.optString("stringValue").takeIf(String::isNotBlank)
            ?: listOf("localizedName", "name", "displayName", "text", "title").asSequence()
                .mapNotNull { firstString(value.opt(it)) }.firstOrNull()
        else -> null
    }
}
