package com.example.applemaps.map

import com.iosmaps.rea.PR
import com.iosmaps.rea.PW
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.Base64
import org.json.JSONArray
import org.json.JSONObject

/**
 * IosPlaceSearch: place-card data from the search server the iPhone Maps app uses (dispatcher.arpc, function 60,
 * PDPlaceRequest type 1 SEARCH). Replaces POST maps.apple.com/data/search, which answers 500 without a browser-only
 * bot-check cookie since 2026-12.
 *
 * One request returns every place with all card sections. Rules read from live replies 2026-12-23:
 *  - a section only comes back when its component carries a filter message (an empty one is enough);
 *  - airport categories also need clientMetadata.enablePreflightVenues and includeAllCategoriesForVenue;
 *  - transit departures/incidents need a time window in the transit schedule filter.
 * [decode] turns the reply into the JSON shape the website used, so ApplePlaceClient.parseRawPlace stays the only parser.
 * SCHEMA holds just the fields that parser reads, under the website's names (iOS "values" -> "value", enum prefixes cut).
 * Failures throw; PlaceCardData logs them as "place ios failed" (auto-uploaded). Runs on that worker thread only.
 */
internal object IosPlaceSearch {
    private const val ENDPOINT = "https://gsp-ssl.ls.apple.com/dispatcher.arpc"
    private const val APPLE_EPOCH = 978_307_200L

    /** component type -> max values. The filter field number equals the component type. */
    private val COMPONENTS = listOf(1 to 1, 2 to 1, 3 to 1, 4 to 1, 5 to 1, 6 to 10, 7 to 20, 10 to 1, 11 to 1, 15 to 1, 20 to 1,
        22 to 1, 23 to 1, 24 to 1, 30 to 1, 40 to 1, 48 to 1, 54 to 1, 64 to 1, 65 to 10, 66 to 1, 83 to 1, 84 to 20, 86 to 1, 89 to 1, 94 to 20)

    fun search(query: String, lat: Double, lon: Double): List<JSONObject> = decode(post(request(query, lat, lon)))

    internal fun request(query: String, lat: Double, lon: Double, nowMs: Long = System.currentTimeMillis()): ByteArray = PW().apply {
        msg(2) { s(1, "US"); s(3, "en-US"); u(19, 1) }               // clientMetadata: country, language, enablePreflightVenues
        s(3, "en-US")
        for ((type, count) in COMPONENTS) msg(5) {
            u(1, type.toLong()); u(3, count.toLong())
            msg(5) { msg(type) { when (type) {
                15 -> u(1, 1)                                        // includeAmenityV2
                23 -> u(1, 1)                                        // canSupportStructuredData
                54 -> u(1, 1)                                        // includeAllCategoriesForVenue
                65 -> u(4, 1)                                        // enableCollectionItemDescription (the quote)
                66 -> u(2, 1)                                        // canSupportTemplateModule (fills TEMPLATE_PLACE "also here")
                11 -> {                                              // same window the website asks for: 30 min + 4 more
                    val start = nowMs / 1000 - APPLE_EPOCH
                    for (f in 5..6) msg(f) { msg(1) { u(1, start); u(2, 1800) }; u(2, 4) }
                    u(8, 1)                                          // includeRealTimeDepartures
                }
            } } }
        }
        u(7, 1)                                                      // SEARCH
        msg(8) { msg(1) {
            u(2, 10); s(3, query)
            msg(4) { msg(1) { d(5, lat - 0.06); d(6, lon - 0.06); d(7, lat + 0.06); d(8, lon + 0.06) } }
        } }
        s(9, "US")
    }.bytes()

    /** Where one train is now (request type 37, component 62), or null when the city does not report it. Worker thread only. */
    fun vehicle(tripId: Long): VehiclePosition? {
        val reply = post(PW().apply {
            msg(2) { s(1, "US"); s(3, "en-US") }
            s(3, "en-US")
            msg(5) { u(1, 62); u(3, 1); msg(5) { msg(62) {} } }
            u(7, 37)                                                 // TRANSIT_VEHICLE_POSITION
            msg(8) { msg(37) { u(1, tripId) } }
            s(9, "US")
        }.bytes())
        var found: VehiclePosition? = null
        fun position(r: PR) {
            var id = 0L; var lat = Double.NaN; var lon = Double.NaN; var time = 0L; var heading: Float? = null
            r.each { f, w, p -> when {
                f == 1 && w == 0 -> { id = p.varint(); true }
                f == 2 && w == 2 -> { p.sub().each { f2, w2, q -> when {
                    f2 == 1 && w2 == 1 -> { lat = q.f64(); true }
                    f2 == 2 && w2 == 1 -> { lon = q.f64(); true }
                    else -> false } }; true }
                f == 3 && w == 0 -> { time = p.varint(); true }
                f == 4 && w == 5 -> { heading = p.f32().takeIf { it.isFinite() && it >= 0f }; true }
                else -> false } }
            if (id == tripId && lat.isFinite() && lon.isFinite())
                found = VehiclePosition(lat, lon, if (time > 0) (time + APPLE_EPOCH) * 1000 else null, heading)
        }
        fun into(r: PR, path: List<Int>) { r.each { f, w, p -> if (f != path[0] || w != 2) false
            else { val s = p.sub(); if (path.size == 1) position(s) else into(s, path.drop(1)); true } } }
        PR(reply).each { f, w, r -> when {
            f == 1 && w == 0 -> { val status = r.varint(); if (status != 0L) throw IOException("iOS train status $status"); true }
            f == 4 && w == 2 -> { into(r.sub(), listOf(4, 8, 62)); true }        // place.component.value.transitVehiclePosition
            f == 10 && w == 2 -> { into(r.sub(), listOf(2, 4, 8, 62)); true }
            else -> false } }
        return found
    }

    /** Every stop of one train in order, with its (live) times. [stopId] = TransitDirection.stopId of the station it was seen at. Worker thread only.
     * Component 11 must be asked too, or Apple leaves the stops out; the window starts in the past, or a train that has left that station is
     * answered with the next one (both seen in live replies 2026-12-29). */
    fun tripStops(tripId: Long, stopId: String): List<TripStop> {
        val start = System.currentTimeMillis() / 1000 - APPLE_EPOCH
        fun PW.windows(first: Int, from: Long, seconds: Long) { for (f in first..first + 1) msg(f) { msg(1) { u(1, from); u(2, seconds) }; u(2, 4) } }
        val place = decode(post(PW().apply {
            msg(2) { s(1, "US"); s(3, "en-US") }
            s(3, "en-US")
            for (type in listOf(11, 67, 68)) msg(5) {
                u(1, type.toLong()); u(3, 60)
                msg(5) { msg(type) { when (type) {
                    11 -> { windows(5, start, 1800); u(8, 1) }
                    68 -> { windows(1, start - 3 * 3600, 27 * 3600); u(4, 1) }   // a night train is on its way for a day
                } } }
            }
            u(7, 39)                                                 // TRANSIT_SCHEDULE_LOOKUP
            msg(8) { msg(39) { u(2, java.lang.Long.parseUnsignedLong(stopId)); u(3, tripId); u(5, 1); u(6, 1) } }
            s(9, "US")
        }.bytes())).firstOrNull() ?: return emptyList()
        val values = place.optJSONArray("component").objects().flatMap { it.optJSONArray("value").objects() }
        val times = values.flatMap { it.optJSONObject("transitTripStopTime")?.optJSONArray("departureSequence").objects() }.associate { q ->
            val d = q.optJSONArray("departure")?.optJSONObject(0)
            q.optString("stopId") to (d?.optDouble("absLiveDepartureTime")?.takeIf(Double::isFinite) ?: d?.optDouble("absDepartureTime")?.takeIf(Double::isFinite)) }
        return values.flatMap { it.optJSONObject("transitTripStop")?.optJSONArray("stopInfo").objects() }.map { s ->
            TripStop(s.optString("transitId"), s.optString("transitName"), times[s.optString("transitId")]?.let { ((it + APPLE_EPOCH) * 1000).toLong() },
                s.optJSONArray("label").objects().mapNotNull { ApplePlaceClient.shield(it.optJSONObject("labelArtwork")) }.distinct()) }
    }

    private fun post(body: ByteArray): ByteArray {
        fun str(x: String) = x.toByteArray().let { byteArrayOf((it.size shr 8).toByte(), it.size.toByte()) + it }
        fun int(v: Int) = byteArrayOf((v ushr 24).toByte(), (v ushr 16).toByte(), (v ushr 8).toByte(), v.toByte())
        val envelope = ByteArrayOutputStream().apply {
            write(byteArrayOf(0, 1)); write(str("en-US_US")); write(str("com.apple.Maps")); write(str("26.1.23B85"))
            write(int(60)); write(int(body.size)); write(body)
        }.toByteArray()
        val conn = (URL(ENDPOINT).openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"; doOutput = true; connectTimeout = 15_000; readTimeout = 15_000
            setRequestProperty("User-Agent", "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0")
        }
        return try {
            conn.outputStream.use { it.write(envelope) }
            ApplePlaceClient.lastHttp = "POST dispatcher ${conn.responseCode}"
            if (conn.responseCode != 200) throw IOException("iOS search http ${conn.responseCode}")
            DataInputStream(conn.inputStream.buffered()).use { inp ->
                inp.readUnsignedShort(); inp.readInt()
                ByteArray(inp.readInt()).also { inp.readFully(it) }
            }
        } finally { conn.disconnect() }
    }

    /** PDPlaceResponse.legacyPlaceResults(4) and mapsResults(10).place(2), in server order. */
    internal fun decode(payload: ByteArray): List<JSONObject> {
        val out = mutableListOf<JSONObject>()
        PR(payload).each { f, w, r ->
            when {
                f == 1 && w == 0 -> { val status = r.varint(); if (status != 0L) throw IOException("iOS search status $status"); true }
                f == 4 && w == 2 -> { out += website(message(r.sub(), "PDPlace")); true }
                f == 10 && w == 2 -> { r.sub().each { f2, w2, r2 ->
                    if (f2 == 2 && w2 == 2) { out += website(message(r2.sub(), "PDPlace")); true } else false }; true }
                else -> false
            }
        }
        return out
    }

    private class Field(val kind: Char, val repeated: Boolean, val name: String, val ref: String)

    /** Schema line: "Message 4m*:component>PDComponent": number, kind, * = repeated, name, message/enum type. */
    private val fields: Map<String, Map<Int, Field>> by lazy {
        SCHEMA.lines().filter { it.isNotBlank() && !it.startsWith("enum ") }.associate { line ->
            val parts = line.split(' ')
            parts[0] to parts.drop(1).associate { p ->
                val key = p.substringBefore(':'); val num = key.takeWhile(Char::isDigit)
                num.toInt() to Field(key[num.length], key.endsWith('*'), p.substringAfter(':').substringBefore('>'), p.substringAfter('>', ""))
            }
        }
    }
    private val enums: Map<String, Map<Long, String>> by lazy {
        SCHEMA.lines().filter { it.startsWith("enum ") }.associate { line ->
            val parts = line.split(' ')
            parts[1] to parts.drop(2).associate { it.substringBefore('=').toLong() to it.substringAfter('=') }
        }
    }

    private fun message(r: PR, type: String): JSONObject {
        val o = JSONObject()
        val known = fields.getValue(type)
        r.each { f, w, p ->
            val d = known[f] ?: return@each false
            fun put(v: Any?) {
                if (v == null) return
                if (d.repeated) (o.optJSONArray(d.name) ?: JSONArray().also { o.put(d.name, it) }).put(v) else o.put(d.name, v)
            }
            fun number(v: Long): Any? = when (d.kind) {
                'u' -> java.lang.Long.toUnsignedString(v)            // ids are strings on the website too
                't' -> v != 0L
                'e' -> enums.getValue(d.ref)[v]
                else -> v
            }
            when {
                w == 2 && d.kind == 'm' -> put(message(p.sub(), d.ref))
                w == 2 && d.kind == 's' -> put(p.str())
                w == 2 && d.kind == 'b' -> { val s = p.sub(); put(Base64.getEncoder().encodeToString(s.b.copyOfRange(s.p, s.end))) }
                w == 2 && d.kind in "uite" -> { val s = p.sub(); while (s.p < s.end) put(number(s.varint())) }   // packed list
                w == 0 && d.kind in "uite" -> put(number(p.varint()))
                w == 1 && d.kind == 'd' -> put(p.f64().takeIf(Double::isFinite))
                else -> return@each false
            }
            true
        }
        return o
    }

    private class Vendor(val name: String, val action: String? = null, val logo: String? = null)

    /** What the website adds for each data vendor (its place pages, 2026-12-23). The iOS reply only names the vendor id. */
    private val VENDORS = mapOf(
        "com.apple" to Vendor("Apple"),
        "com.yelp" to Vendor("Yelp", "http://yelp.com/apple_maps_action", "button-yelp-logo-6"),
        "siri_kg" to Vendor("Wikipedia", "https://gsp-ssl.ls.apple.com/action_url_redirector/siri_kg", "button-wikipedia-1"),
        "com.foursquare_v2" to Vendor("Foursquare", "https://foursquare.com/mapaction", "button-foursquare-1"),
        "com.opentable" to Vendor("OpenTable", "https://www.opentable.com/apple_maps_action", "button-opentable-1"),
        "org.wikipedia" to Vendor("Wikipedia"), "com.foursquare" to Vendor("Foursquare"),
        "com.tripadvisor" to Vendor("Tripadvisor"), "com.booking" to Vendor("Booking.com"),
    )

    private fun credit(attribution: JSONObject?) {
        val v = VENDORS[attribution?.optString("vendorId")] ?: return
        attribution!!.put("displayName", v.name)
        v.action?.let { attribution.put("baseActionUrl", it) }
        v.logo?.let { attribution.put("logoUrls", JSONArray().put("https://gspe21-ssl.ls.apple.com/attributionsearch/$it@2x.png")) }
    }

    private fun actionUrl(attribution: JSONObject?, component: String, id: String): String? {
        val base = attribution?.optString("baseActionUrl").orEmpty(); val item = attribution?.optString("externalItemId").orEmpty()
        return if (base.isEmpty() || item.isEmpty() || id.isEmpty()) null
        else "$base?id=$item&component=$component&cid=$id&action=view&language=en-US"
    }

    private fun JSONArray?.objects(): List<JSONObject> = if (this == null) emptyList() else (0 until length()).mapNotNull(::optJSONObject)

    /** Adds the fields the website works out itself: vendor names/logos/links, address lines, formatted US phone, place centre. */
    private fun website(place: JSONObject): JSONObject {
        for (c in place.optJSONArray("component").objects()) {
            val attribution = c.optJSONObject("attribution")
            credit(attribution)
            // iOS sends Apple's per-topic ratings in any order; the parser (and the website) expect the overall one first.
            if (c.optString("type") == "COMPONENT_TYPE_RATING") c.put("value", JSONArray(c.optJSONArray("value").objects()
                .sortedBy { it.optJSONObject("rating")?.has("appleRatingCategory") == true }))
            for (v in c.optJSONArray("value").objects()) {
                v.optJSONObject("review")?.let { r -> actionUrl(attribution, "review", r.optString("reviewId"))?.let { r.put("viewReviewActionUrl", it) } }
                v.optJSONObject("categorizedPhotos")?.optJSONArray("photo").objects().forEach { p ->
                    val a = p.optJSONObject("attribution"); credit(a)
                    actionUrl(a, "photo", p.optJSONObject("photo")?.optString("photoId").orEmpty())?.let { p.put("viewPhotoActionUrl", it) }
                }
                v.optJSONObject("textBlock")?.let { t ->
                    attribution?.optJSONArray("attributionUrls")?.optString(0)?.takeIf(String::isNotBlank)?.let { t.put("attributionUrl", it) } }
                v.optJSONObject("templatePlace")?.optJSONArray("templateData").objects().forEach { t ->
                    t.optJSONObject("footer")?.optJSONObject("ratingData")?.let { r -> VENDORS[r.optString("vendorId")]?.let { r.put("vendorName", it.name) } } }
                v.optJSONObject("address")?.optJSONArray("localizedAddress")?.optJSONObject(0)?.optJSONObject("address")?.let { a ->
                    c.put("type", "COMPONENT_TYPE_ADDRESS_OBJECT")
                    v.put("addressObject", a.put("getDisplayLocality", a.optJSONObject("structuredAddress")?.optString("locality").orEmpty()))
                }
                // The iOS reply adds an "All Categories" entry the website never sent; the card has no button for it.
                v.optJSONObject("browseCategories")?.let { b -> b.put("browseCategory",
                    JSONArray(b.optJSONArray("browseCategory").objects().filterNot { it.optBoolean("isAllCategoryForVenue") })) }
                v.optJSONObject("entity")?.let { e -> US_PHONE.matchEntire(e.optString("telephone"))?.destructured?.let { (x, y, z) ->
                    e.put("phoneNumberFormatted", "+1 ($x) $y-$z") } }
                // AppleBrowseClient needs mapsId.shardedId.center; the reply does not always carry it.
                v.optJSONObject("placeInfo")?.optJSONObject("center")?.let { center ->
                    val maps = place.optJSONObject("mapsId") ?: JSONObject().also { place.put("mapsId", it) }
                    val id = maps.optJSONObject("shardedId") ?: JSONObject().also { maps.put("shardedId", it) }
                    if (!id.has("center")) id.put("center", center)
                }
            }
        }
        return place
    }

    private val US_PHONE = Regex("""\+1(\d{3})(\d{3})(\d{4})""")

    private const val SCHEMA = """
PDPlace 1u:muid 4m*:component>PDComponent 7m:mapsId>PDMapsIdentifier
PDComponent 1e:type>ComponentType 7m:attribution>PDAttribution 8m*:value>PDComponentValue
PDAttribution 1s:vendorId 2s:externalItemId 4s*:attributionUrls
PDComponentValue 1m:entity>PDEntity 2m:placeInfo>PDPlaceInfo 3m:accessInfo>PDRoadAccessInfo 4m:bounds>PDBounds 5m:address>PDAddress 6m:rating>PDRating 7m:review>PDReview 10m:transitInfo>PDTransitInfo 11m:transitSchedule>PDTransitSchedule 15m:amenities>PDAmenities 20m:transitIncident>PDTransitIncident 22m:textBlock>PDTextBlock 23m:factoid>PDFactoid 24m:transitAttribution>PDTransitAttribution 30m:resultSnippet>PDResultSnippet 40m:quickLink>PDQuickLink 48m:venueInfo>PDVenueInfo 67m:transitTripStop>PDTransitTripStop 68m:transitTripStopTime>PDTransitTripStopTime 54m:browseCategories>PDBrowseCategories 64m:businessHours>PDBusinessHours 65m:placeCollection>PDPlaceCollection 83m:containmentPlace>PDContainmentPlace 84m:categorizedPhotos>PDCategorizedPhotos 86m:about>PDAbout 89m:templatePlace>PDTemplatePlace 94m:actionData>PDActionData
PDEntity 1e:type>PDEntityType 2s:telephone 6s:url 10m*:name>LocalizedString 12m*:localizedCategory>PDCategory 31u:buildingId
LocalizedString 3s:stringValue
PDCategory 1i:level 3m*:localizedName>LocalizedString
PDPlaceInfo 1m:center>LatLng 4m:timezone>Timezone
LatLng 1d:lat 2d:lng
Timezone 1s:identifier
PDRoadAccessInfo 1m*:roadAccessPoint>RoadAccessPoint
RoadAccessPoint 1m:location>LatLng 3e:walkingDirection>RoadAccessPointWalkingDirection 4e:drivingDirection>RoadAccessPointDrivingDirection
PDBounds 1m:mapRegion>MapRegion
MapRegion 5d:southLat 6d:westLng 7d:northLat 8d:eastLng
PDAddress 1m*:localizedAddress>PDLocalizedAddress
PDLocalizedAddress 3m:address>Address
Address 11s*:formattedAddressLines 15m:structuredAddress>StructuredAddress
StructuredAddress 6s:locality
PDRating 1e:ratingType>PDRatingType 2d:score 3d:maxScore 4i:numRatingsUsedForScore 5m*:appleRatingCategory>LocalizedString
PDReview 1m*:snippet>LocalizedString 2d:reviewTime 4m:reviewer>PDUser 5s:reviewId 6m:rating>PDRating
PDUser 1s:name 2m:image>PDPhoto
PDPhoto 1s:photoId 2m*:photoVersion>PDPhotoContent
PDPhotoContent 1i:width 3s:url 4e:urlType>UrlType
PDTransitInfo 1m*:line>PBTransitLine 9m*:label>PDTransitLabel 13s:title 16m*:stopInfo>PDStopInfo
PBTransitLine 3m:artwork>PBTransitArtwork 7u:muid 28s:nameDisplayString
PBTransitArtwork 10m:shield>PBTransitShield
PBTransitShield 2s:shieldText 3i:shieldEnumValue 4s:shieldColor
PDTransitLabel 4m:labelArtwork>PBTransitArtwork
PDStopInfo 1u:muid 4m:timezone>Timezone
PDTransitSchedule 1m*:departureSequence>PDDepartureSequence 2m:departurePredicateCountdown>PDDeparturePredicate 6m*:departureSequenceContainer>PDDepartureSequenceContainer
PDDepartureSequence 1u:lineId 2u:stopId 5m*:departure>PDDeparture 6m*:departureFrequency>PDDepartureFrequency 12s:directionNameString 13s:headsignString 15m:artwork>PBTransitArtwork 17s:displayName
PDDeparture 1d:absDepartureTime 5d:absLiveDepartureTime 6t:isCanceled 7u:referenceTripId 8m:realTimeStatus>FormattedString 10e:realTimeStatusInfo>PDDepartureRealTimeStatusInfo
FormattedString 3s*:formatString
PDTransitTripStop 1m*:stopInfo>PDTransitInfoSnippet
PDTransitInfoSnippet 4m*:label>PDTransitLabel 5u:transitId 7s:transitName
PDTransitTripStopTime 2m*:departureSequence>PDDepartureSequence
PDDepartureFrequency 1i:minDepartureFrequency 2i:maxDepartureFrequency 7i:displayDepartureFrequency
PDDeparturePredicate 1m:timeRange>PDTimeRange
PDTimeRange 2i:duration
PDDepartureSequenceContainer 1u*:departureSequenceIndex 2m*:label>PDTransitLabel 4s:displayName
PDAmenities 1m*:amenity>PDAmenityValue 2m*:amenityV2>PDAmenityValue 3i:expandThreshold
PDAmenityValue 1e:amenityType>PDAmenityValueAmenityType 2t:amenityPresent 3s:vendorId 5m*:name>LocalizedString 6s:symbolImageName
PDTransitIncident 1m*:transitIncident>PBTransitIncident
PBTransitIncident 5e:iconEnum>PBTransitIncidentIconEnum 8i:creationDatetime 9i:updatedDatetime 10m*:affectedEntity>PBTransitIncidentEntity 12s:longDescriptionString 14s:titleString 15s:messageString
PBTransitIncidentEntity 1u:affectedMuid
PDTextBlock 1s:title 2s:text
PDFactoid 1s:title 2s:text 3d:number 7m:placeId>PDMapsIdentifier 9e:entryType>PDFactoidEntryType
PDMapsIdentifier 1m:shardedId>PDShardedId
PDShardedId 1u:muid 2m:center>LatLng
PDTransitAttribution 1s*:providerName
PDResultSnippet 1s:name
PDQuickLink 1m*:quickLinkItem>PDQuickLinkItem
PDQuickLinkItem 1s:title 2s:url 3s:appAdamId 7s:symbolImageName
PDVenueInfo 1m*:venueFeatureId>PDVenueIdentifier 4m:itemList>PDVenueItemList 3m:featureValue>PDVenueFeatureValue
PDVenueIdentifier 1u:venueId 2u:buildingId 3u:levelId
PDVenueItemList 1s:title 2s*:item
PDVenueFeatureValue 1m:featureVenue>PDFeatureVenue
PDFeatureVenue 1m:venueContainer>PDVenueContainer 2m*:building>PDVenueBuilding 3m*:level>PDVenueLevel
PDVenueContainer 1u:venueId 2u*:buildingId 3m:label>PDVenueLabel 5u:muid
PDVenueLabel 1s:name 2s:nameShort
PDVenueBuilding 1u:buildingId 2u*:levelId 3m:label>PDVenueLabel 4u:muid
PDVenueLevel 1u:levelId 3m:label>PDVenueLabel
PDBrowseCategories 1m*:browseCategory>PDBrowseCategory
PDBrowseCategory 1b:suggestionEntryMetadata 2s:displayString 4m*:subCategory>PDBrowseCategory 6s:popularDisplayToken 9e:subCategoryType>BrowseSubcategoryType 12t:isAllCategoryForVenue
PDBusinessHours 1m*:weeklyHours>PDHours
PDHours 1e*:day>PDHoursDays 2m*:timeRange>PDLocalTimeRange
PDLocalTimeRange 1i:from 2i:to
PDContainmentPlace 2m:containmentLine>FormattedString
PDCategorizedPhotos 1s:categoryId 2m*:categoryName>LocalizedString 3m*:photo>PDCaptionedPhoto 4i:photosAvailable
PDCaptionedPhoto 1s:caption 2s:author 5m:photo>PDPhoto 12m:attribution>PDAttribution
PDAbout 1m*:text>LocalizedString
PDTemplatePlace 1m*:templateData>PDTemplateData
PDPlaceCollection 1m*:displayTitle>LocalizedString 3m*:photo>PDCaptionedPhoto 9i:numItems 13s:url 15m:publisher>PDPublisher 21m*:collectionItemDescription>LocalizedString
PDPublisher 1m:publisherId>PDMapsIdentifier
StyleAttributes 1m*:attribute>StyleAttribute
StyleAttribute 1i:key 2i:value
PDTemplateData 1m:mapsId>PDMapsIdentifier 3m*:title>LocalizedString 5m:poiIcon>StyleAttributes 6m:photo>PDPhoto 7m:footer>PDDataItem 8m:timezone>Timezone
PDDataItem 1e:type>ItemType 2m:ratingData>PDRatingData
PDRatingData 1m*:rating>PDRating 2s:vendorId
PDActionData 3m*:actionLink>PDActionLink 4s:winningAdamId 5s:categoryId
PDActionLink 1s:appAdamId 2m*:link>PDLink
PDLink 2m:quickLinkParams>PDQuickLinkActionDataParams 3m:appClipParams>PDAppClipActionDataParams
PDAppClipActionDataParams 2s:url
PDQuickLinkActionDataParams 1s:title 2s:url 3s:appAdamId 4s:symbolImageName
enum BrowseSubcategoryType 0=BROWSE_SUBCATEGORY_TYPE_UNKNOWN 1=BROWSE_SUBCATEGORY_TYPE_SUBCATEGORIES 2=BROWSE_SUBCATEGORY_TYPE_BUILDINGS
enum ComponentType 1=COMPONENT_TYPE_ENTITY 2=COMPONENT_TYPE_PLACE_INFO 3=COMPONENT_TYPE_ROAD_ACCESS_INFO 4=COMPONENT_TYPE_BOUNDS 5=COMPONENT_TYPE_ADDRESS 6=COMPONENT_TYPE_RATING 7=COMPONENT_TYPE_REVIEW 10=COMPONENT_TYPE_TRANSIT_INFO 11=COMPONENT_TYPE_TRANSIT_SCHEDULE 15=COMPONENT_TYPE_AMENITIES 20=COMPONENT_TYPE_TRANSIT_INCIDENT 22=COMPONENT_TYPE_TEXT_BLOCK 23=COMPONENT_TYPE_FACTOID 24=COMPONENT_TYPE_TRANSIT_ATTRIBUTION 30=COMPONENT_TYPE_RESULT_SNIPPET 40=COMPONENT_TYPE_QUICK_LINK 48=COMPONENT_TYPE_VENUE_INFO 54=COMPONENT_TYPE_BROWSE_CATEGORIES 64=COMPONENT_TYPE_BUSINESS_HOURS 65=COMPONENT_TYPE_PLACE_COLLECTION 83=COMPONENT_TYPE_CONTAINMENT_PLACE 84=COMPONENT_TYPE_CATEGORIZED_PHOTOS 86=COMPONENT_TYPE_ABOUT 89=COMPONENT_TYPE_TEMPLATE_PLACE 94=COMPONENT_TYPE_ACTION_DATA
enum ItemType 0=ITEM_TYPE_UNKNOWN 1=ITEM_TYPE_RATING 2=ITEM_TYPE_CATEGORY 3=ITEM_TYPE_FACTOID 4=ITEM_TYPE_BUSINESS_HOURS 5=ITEM_TYPE_LOCATION
enum PBTransitIncidentIconEnum 0=ICON_WARNING 1=ICON_CONSTRUCTION
enum PDAmenityValueAmenityType 0=UNKNOWN 1=ACCEPTS_CREDIT_CARDS 2=WHEELCHAIR_ACCESSIBLE 3=GOOD_FOR_KIDS 4=HAS_DELIVERY 5=ALLOWS_PETS 6=OPEN_24_HOURS 7=HAS_FITNESS_CENTER 8=HAS_FREE_BREAKFAST 9=HAS_SPA 10=HAS_SWIMMING_POOL 11=HAS_WIFI 12=HAS_FREE_WIFI 13=HAS_FREE_INTERNET 14=HAS_SHUTTLE_BUS 15=HAS_AIRPORT_TRANSPORTATION 16=HAS_PARKING 17=HAS_PARKING_GARAGE 18=HAS_FREE_PARKING 19=SMOKING_ALLOWED 20=TAKES_RESERVATIONS 21=ACCEPTS_APPLE_PAY 22=HAS_GENDER_NEUTRAL_RESTROOM 23=HAS_TAKE_OUT 24=BY_APPOINTMENT_ONLY 25=GOOD_FOR_GROUPS 26=HAS_SCENIC_VIEW 27=HAS_OUTDOOR_SEATING 28=HAS_WATERFRONT 29=HAS_BEACHFRONT 30=ALLOWS_DOGS 31=HAS_DRIVE_THROUGH 32=HAS_FULL_BAR 33=HAS_VEGETARIAN_OPTIONS 34=HAS_VEGAN_OPTIONS 35=HAS_GLUTENFREE_OPTIONS 36=HAS_SOY_FREE_OPTIONS 37=HAS_HALAL_OPTIONS 38=HAS_DAIRY_FREE_OPTIONS 39=HAS_MEETING_ROOMS 40=NON_SMOKING_THROUGHOUT 41=HAS_NON_SMOKING_ROOMS 42=HAS_FAMILY_ROOMS 43=HAS_BAR_LOUNGE 44=HAS_RESTAURANT 45=HAS_LAUNDRY_SERVICE 46=HAS_LARGE_TABLES 47=HAS_PRIVATE_ROOMS 48=HAS_HIGH_CHAIRS 49=HAS_SELF_ORDERING_ONLINE 50=HAS_ONLINE_QUEUING 51=HAS_SEATING_FOR_COUPLES 52=HAS_CHILDREN_DISCOUNT 53=HAS_IMAX 54=DEVICE_TRADE_IN_FOR_CREDIT 55=FREE_TODAY_AT_APPLE_SESSIONS 56=SMALL_BUSINESS_SOLUTIONS 57=HARDWARE_REPAIRS_AND_SUPPORT 58=GENIUS_BAR_WALK_INS 59=APPLE_AUTHORIZED_SERVICE_PROVIDER 60=OFFERS_SAME_DAY_IPHONE_SCREEN_REPAIR 61=WALK_IN_REPAIRS 62=APPLE_AUTHORIZED_DROPOFF_LOCATION
enum PDDepartureRealTimeStatusInfo 0=UNKNOWN 1=SCHEDULED 2=ON_TIME 3=DELAYS
enum PDEntityType 0=UNKNOWN_PLACE_TYPE 1=COUNTRY 2=ADMINISTRATIVE_AREA 4=SUB_ADMINISTRATIVE_AREA 16=LOCALITY 35=TIME_ZONE 43=SUB_LOCALITY 44=OCEAN 45=AOI 46=INLAND_WATER 47=BUSINESS 48=ISLAND 49=STREET 50=ADMIN 51=POSTAL 54=INTERSECTION 55=BUILDING 57=ADDRESS 61=CONTINENT 63=REGION 64=DIVISION 65=PHYSICAL_FEATURE
enum PDFactoidEntryType 0=UNKNOWN 1=NUM_PORTS 5=ELEVATION
enum PDHoursDays 0=EVERYDAY 1=SUNDAY 2=MONDAY 3=TUESDAY 4=WEDNESDAY 5=THURSDAY 6=FRIDAY 7=SATURDAY
enum PDRatingType 0=UNKNOWN 1=USER_RATING 2=QUALITY_RATING 3=PRICE_RANGE 4=APPLE_RATING
enum RoadAccessPointDrivingDirection 0=NONE 1=ENTRY 2=EXIT 3=ENTRY_EXIT 4=DESTINATION
enum RoadAccessPointWalkingDirection 0=NONE 1=ENTRY 2=EXIT 3=ENTRY_EXIT 4=DESTINATION
enum UrlType 0=URL_TYPE_REGULAR 1=URL_TYPE_AMP_TEMPLATE
"""
}
