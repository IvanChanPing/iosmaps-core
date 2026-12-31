package com.example.applemaps.map

import kotlin.math.abs

data class Review(
    val author: String,
    val text: String,
    val rating: Int? = null,
    val authorUri: String? = null,
    val relativePublishTime: String? = null,
    val avatarUrl: String? = null,   // Apple reviewer.image.photoVersion (largest)
    val url: String? = null,         // Apple viewReviewActionUrl (vendor review page)
)

data class PlaceAttribution(val text: String, val uri: String? = null)

data class PlacePhoto(
    val url: String,
    val caption: String? = null,
    val author: String? = null,
    val provider: String? = null,
    val actionUri: String? = null,
)

data class PlacePhotoAlbum(val title: String, val photos: List<PlacePhoto>)
data class PlaceAmenity(val name: String, val symbolName: String? = null)

/** One row of Apple's "Ratings" box (Overall / Customer Service / …): [score] is 0..1, shown as a thumbs-up %. */
data class RatingCategory(val title: String, val score: Double, val count: Int? = null)

data class RestaurantMenuItem(
    val name: String,
    val description: String? = null,
    val price: String? = null,
    val imageUrl: String? = null,
    val sourceUrl: String? = null,
)

data class RestaurantMenuSection(val name: String, val items: List<RestaurantMenuItem>)

data class RestaurantMenu(
    val name: String? = null,
    val sourceUrl: String,
    val sourceName: String,
    val sections: List<RestaurantMenuSection>,
)

/**
 * A source-backed transaction offered by Apple for the selected place. [PlaceCardHeader] renders
 * these as Reserve, Tickets, Order, or Showtimes buttons; parser and live-place UI coverage is proven.
 */
enum class PlaceActionKind { RESERVE, TICKETS, ORDER, SHOWTIMES }

data class PlaceAction(val kind: PlaceActionKind, val url: String)

/** A guide the place is in (Apple PLACE_COLLECTION); [quote] = what the guide says about this place. */
data class PlaceGuide(
    val title: String,
    val publisher: String? = null,
    val photoUrl: String? = null,
    val url: String? = null,
    val placeCount: Int? = null,
    val quote: String? = null,
)

data class RelatedPlace(
    val id: String,
    val name: String,
    val rating: Double? = null,
    val ratingMaximum: Double? = null,
    val ratingCount: Int? = null,
    val ratingSource: String? = null,
    val poiType: Int? = null,   // Apple poiIcon attribute 6 = the map icon's number
)

data class PlaceBounds(
    val southLat: Double,
    val westLon: Double,
    val northLat: Double,
    val eastLon: Double,
)

data class VenueTerminal(val name: String, val levels: List<String>)
data class AirportBrowseCategory(val label: String, val query: String, val subcategories: List<String> = emptyList(),
    // Apple browseCategory.subCategoryType (e.g. BROWSE_SUBCATEGORY_TYPE_BUILDINGS -> iOS shows the terminal filter bar)
    // and the base64 suggestionEntryMetadata token that identifies the category in Apple's search requests.
    val subCategoryType: String? = null, val metadata: String? = null)
data class PlaceAccessPoint(val lat: Double, val lon: Double, val walking: Boolean, val driving: Boolean)
data class AirportDetails(
    val code: String? = null,
    val terminals: List<VenueTerminal> = emptyList(),
    val airlines: List<String> = emptyList(),
    val browseCategories: List<AirportBrowseCategory> = emptyList(),
    val bounds: PlaceBounds? = null,
    val accessPoints: List<PlaceAccessPoint> = emptyList(),
    val elevationMeters: Double? = null,
    // VENUE_INFO featureVenue ids (unsigned u64 as decimal strings): the airport venue, buildingId -> terminal name,
    // levelId -> floor name. Used by the airport category lists (venue-filtered iOS search, AirportVenueSearch).
    val venueId: String? = null,
    val buildingNames: Map<String, String> = emptyMap(),
    val levelNames: Map<String, String> = emptyMap(),
    // featureVenue building[].muid — the place ids of the terminals themselves; the Terminals list keeps only these rows
    val buildingMuids: Set<String> = emptySet(),
)

/**
 * Transit station data (iOS station card "Departures", line sheet, Advisories) parsed from Apple's TRANSIT_INFO /
 * TRANSIT_SCHEDULE / TRANSIT_INCIDENT / TRANSIT_ATTRIBUTION components (live maps.apple.com search + place page,
 * Astor Place Station 2026-12-07). Times are unix ms (Apple sends seconds since 2001; +978307200 s).
 */
data class TransitShield(val text: String, val color: Long?, val express: Boolean)
data class TransitDeparture(val scheduledMs: Long, val liveMs: Long?, val status: String?, val statusText: String?, val canceled: Boolean,
    val tripId: Long? = null) {   // Apple referenceTripId (unsigned bits): key for the live train position
    val timeMs: Long get() = liveMs ?: scheduledMs
}
/** Live train position (Apple PBTransitVehiclePosition). heading = degrees from north, null when not reported. */
data class VehiclePosition(val lat: Double, val lon: Double, val timeMs: Long?, val heading: Float?) {
    fun ageMs(): Long = timeMs?.let { System.currentTimeMillis() - it } ?: -1
}
/** One departure board row: a line in one direction ("Downtown to Brooklyn Bridge–City Hall"). */
data class TransitDirection(
    val lineMuid: String,
    val name: String,
    val direction: String?,
    val shield: TransitShield?,
    val departures: List<TransitDeparture>,
    val frequency: String?,   // "Every 9 min" / "Every 4–11 min" from departureFrequency
    val stopId: String? = null,   // this station for the trains of this row; with a departure's tripId the key for all stops of that train
)
/** One stop of one train. shields = the other lines that stop there. */
data class TripStop(val id: String, val name: String, val timeMs: Long?, val shields: List<TransitShield>)
/** One white box on the card ("6 Train"): Apple's departureSequenceContainer, or one line when absent. */
data class TransitGroup(val title: String, val shield: TransitShield?, val directions: List<TransitDirection>)
data class TransitIncident(val title: String, val message: String?, val details: String?, val updatedMs: Long?, val icon: String?, val lineMuids: List<String>)
data class TransitDetails(
    val groups: List<TransitGroup>,
    val incidents: List<TransitIncident>,
    val provider: String?,
    val timezone: String,
    val windowSec: Long,      // departurePredicateCountdown.timeRange.duration (countdown window, 1800 in the sample)
    val fetchedMs: Long,
)

/** A place shown in the sheet. Fields mirror the measured Apple card (title/category·locality/details). */
data class Place(
    val name: String,
    val category: String,     // "Train Station", "Restaurant", … (measured subtitle prefix)
    val locality: String,     // "Chelsea, Manhattan" (measured accent link)
    val address: String,
    val lat: Double,
    val lon: Double,
    // rich card fields — populated directly by the on-device Apple place client or configured Places SDK client
    val phone: String? = null,
    val website: String? = null,
    val hours: String? = null,
    val weeklyHours: List<String> = emptyList(),
    val open: Boolean? = null,
    val nextTransition: String? = null, // source-truth "Closes 7:00 PM" / "Opens tomorrow 9:00 AM"
    val rating: Double? = null,
    val ratingCount: Int? = null,
    val ratingCountFormatted: String? = null,
    val ratingSource: String? = null,
    val ratingSourceUrl: String? = null,  // rating attribution web link (e.g. http://yelp.com/biz/...) -> "Open Yelp"
    val ratingLogoUrl: String? = null,    // rating attribution logoUrls (@2x preferred)
    val ratingCategories: List<RatingCategory> = emptyList(), // APPLE_RATING rows, Overall first
    val priceLevel: Int? = null,   // 1–4 → COST ribbon ($ .. $$$$); null = unknown (Google price_level 0 → null)
    val description: String? = null,
    val aboutAttribution: PlaceAttribution? = null,
    val amenities: List<String> = emptyList(),
    val amenityDetails: List<PlaceAmenity> = emptyList(),
    val photoLabels: List<String> = emptyList(),
    val photoUrls: List<String> = emptyList(),   // resolved provider image URIs shown by Coil
    val photoAttributionUrls: List<String?> = emptyList(),
    val photoAlbums: List<PlacePhotoAlbum> = emptyList(),
    val availablePhotoCount: Int? = null,
    val reviews: List<Review> = emptyList(),
    val alsoHere: List<String> = emptyList(),
    val relatedPlaces: List<RelatedPlace> = emptyList(),
    val airportDetails: AirportDetails? = null,
    val transit: TransitDetails? = null,
    val dataAttributions: List<PlaceAttribution> = emptyList(),
    val placeActions: List<PlaceAction> = emptyList(),
    val menuUrl: String? = null,
    val restaurantMenu: RestaurantMenu? = null,
    val addressLines: List<String> = emptyList(),   // as Apple splits them; [address] is the same on one line
    val amenityVisibleCount: Int? = null,           // rows Apple shows before MORE (expandThreshold)
    val acceptsApplePay: Boolean = false,
    val acceptsContactless: Boolean = false,
    val guides: List<PlaceGuide> = emptyList(),
) {
    val coords: String
        get() = "%.5f° %s, %.5f° %s".format(abs(lat), if (lat >= 0) "N" else "S", abs(lon), if (lon >= 0) "E" else "W")
}
