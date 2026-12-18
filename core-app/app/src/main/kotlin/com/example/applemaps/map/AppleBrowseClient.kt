package com.example.applemaps.map

import org.json.JSONArray
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import java.time.ZonedDateTime
import java.util.Locale
import java.util.TimeZone
import java.util.UUID

data class AppleBrowsePlace(val id: String, val place: Place, val note: String? = null)
data class AppleCategoryResults(val title: String, val places: List<AppleBrowsePlace>)

/**
 * Purpose: reuse the working iosmaps-apple-web full-search client for rich place-card data.
 * Invocation: ApplePlaceClient.lookupNear, on the existing PlaceCardData worker.
 * Contract: category/search parsing and transport are copied unchanged from the web app;
 * retain the complete source Place instead of refetching an autocomplete suggestion.
 * No home-feed/Guide functionality or additional dependency is imported.
 * Verification: canonical web client and real Sunrise/Sunset response return hours/About/amenities;
 * Google SDK integration still requires Android compilation and phone UI acceptance.
 */
internal object AppleBrowseClient {
    private const val USER_AGENT =
        "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15"
    private const val APPLE_EPOCH_UNIX_SECONDS = 978_307_200L

    /** Purpose: request the same rich search used by the working web app.
     * Invocation: lookupNear worker. Contract: valid coordinates, bounded HTTPS timeouts,
     * opaque Apple IDs and source-only component values. Verification: real source response. */
    fun category(query: String, lat: Double, lon: Double): AppleCategoryResults? {
        if (query.isBlank() || lat !in -90.0..90.0 || lon !in -180.0..180.0) return null
        val now = ZonedDateTime.now()
        val appleTime = System.currentTimeMillis() / 1000L - APPLE_EPOCH_UNIX_SECONDS
        val timezoneHours = TimeZone.getDefault().getOffset(System.currentTimeMillis()) / 3_600_000
        val serviceTag = UUID.randomUUID().toString()
        val body = JSONObject()
            .put("ull", JSONObject.NULL)
            .put("timeSinceMapViewportChanged", 1)
            .put("sll", JSONObject().put("lat", lat).put("lng", lon))
            .put("span", JSONObject().put("latitudeDelta", 0.12).put("longitudeDelta", 0.12))
            .put("dcc", Locale.getDefault().country.uppercase().ifBlank { "US" })
            .put("q", query)
            .put(
                "clientTimeInfo",
                JSONObject()
                    .put("clientRequestTime", appleTime)
                    .put("clientTimezoneOffset", timezoneHours)
                    .put("clientHourOfDay", now.hour)
                    .put("clientDayOfWeek", now.dayOfWeek.value),
            )
            .put(
                "analyticMetadata",
                JSONObject()
                    .put("appIdentifier", "com.apple.MapsWeb")
                    .put("appMajorVersion", "1")
                    .put("appMinorVersion", "1.7.378")
                    .put("isInternalInstall", false)
                    .put("isFromAPI", false)
                    .put(
                        "requestTime",
                        JSONObject()
                            .put("timeRoundedToHour", appleTime)
                            .put("timezoneOffsetFromGmtInHours", timezoneHours),
                    )
                    .put("serviceTag", JSONObject().put("tag", serviceTag))
                    .put("hardwareModel", "Android")
                    .put("osVersion", "Android")
                    .put("productName", "Android")
                    .put(
                        "sessionId",
                        JSONObject()
                            .put("high", appleTime)
                            .put("low", (appleTime xor query.hashCode().toLong()) and Long.MAX_VALUE),
                    )
                    .put("relativeTimestamp", 0)
                    .put("sequenceNumber", 1),
            )
        return parseCategoryResponse(query, post("https://maps.apple.com/data/search", body))
    }

    /** Purpose: retain only real place rows from a successful full-search response.
     * Invocation: category. Contract: Guides/non-place rows are excluded; fields use the
     * existing ApplePlaceClient parser. Verification: canonical source and real response. */
    internal fun parseCategoryResponse(query: String, raw: String): AppleCategoryResults? {
        val root = runCatching { JSONObject(raw) }.getOrNull() ?: return null
        if (root.optString("status") != "STATUS_SUCCESS") return null
        val results = root.optJSONArray("mapsResult") ?: return null
        val places = mutableListOf<AppleBrowsePlace>()
        for (index in 0 until results.length()) {
            val result = results.optJSONObject(index) ?: continue
            if (result.optString("resultType") != "MAPS_RESULT_TYPE_PLACE") continue
            parsePlace(result.optJSONObject("place") ?: continue)?.let(places::add)
        }
        return AppleCategoryResults(query, places)
    }

    /** Purpose: carry each rich source Place together with its original Apple identity.
     * Invocation: category response parsing. Contract: require finite in-range coordinates
     * and a source name; no invented sections. Verification: canonical web implementation. */
    private fun parsePlace(raw: JSONObject): AppleBrowsePlace? {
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

    /** Purpose: configure the existing Apple HTTPS request contract.
     * Invocation: worker-only post. Contract: original headers, 15-second connect/read bounds.
     * Verification: unchanged canonical web transport. */
    private fun connection(url: String) = (URL(url).openConnection() as HttpURLConnection).apply {
        setRequestProperty("User-Agent", USER_AGENT)
        setRequestProperty("Origin", "https://maps.apple.com")
        setRequestProperty("Referer", "https://maps.apple.com/")
        connectTimeout = 15_000
        readTimeout = 15_000
        instanceFollowRedirects = true
    }

    /** Purpose: retrieve full-search JSON off the UI thread.
     * Invocation: category. Contract: close request/response streams and disconnect on every path.
     * Verification: canonical source and live Apple endpoint; phone integration pending. */
    private fun post(url: String, body: JSONObject): String {
        val connection = connection(url).apply {
            requestMethod = "POST"
            doOutput = true
            setRequestProperty("Content-Type", "application/json")
        }
        return try {
            connection.outputStream.use { it.write(body.toString().toByteArray(Charsets.UTF_8)) }
            // Preserve lookup HTTP diagnostics on the winning full-search route (emitted by PlaceCardData).
            ApplePlaceClient.lastHttp = "POST ${connection.responseCode} enc=${connection.contentEncoding} type=${connection.contentType}"
            connection.inputStream.bufferedReader().use { it.readText() }
        } finally {
            connection.disconnect()
        }
    }
}
