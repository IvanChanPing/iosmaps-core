// Apple Maps links (app/src/main/kotlin/com/iosmaps/rea/MapLinks.kt): Apple's own documentation examples and the older form.
// Run: kotlinc MapLinks.kt MapLinksCheck.kt -include-runtime -d check.jar && java -jar check.jar
import com.iosmaps.rea.MapLinks
import com.iosmaps.rea.MapLinks.Action
import com.iosmaps.rea.MapLinks.Frame
import com.iosmaps.rea.MapLinks.Home
import com.iosmaps.rea.MapLinks.Link
import com.iosmaps.rea.MapLinks.MyLocation
import com.iosmaps.rea.MapLinks.Place
import com.iosmaps.rea.MapLinks.Point
import com.iosmaps.rea.MapLinks.Search
import com.iosmaps.rea.MapLinks.Spot
import com.iosmaps.rea.MapLinks.Trip

private var bad = 0
private fun want(link: String, map: String?, action: Action) {
    val got = MapLinks.parse(link); val ok = got == Link(action, map)
    println((if (ok) "ok   " else "FAIL ") + link + if (ok) "" else "\n     got $got"); if (!ok) bad++
}
fun main() {
    val b = "https://maps.apple.com"
    want("$b/place?coordinate=40.779092,-73.962932", null, Place(Spot(point = Point(40.779092, -73.962932)), null))
    want("$b/place?address=1000%20Fifth%20Ave,%20NY", null, Place(Spot(text = "1000 Fifth Ave, NY"), null))
    want("$b/place?place-id=IF149E70A3B3C4CB2", null, Place(Spot(muid = 0xF149E70A3B3C4CB2uL.toLong()), null))
    want("$b/place?coordinate=40.864791,-73.931723&name=My%20Favorite%20Place", null, Place(Spot(point = Point(40.864791, -73.931723)), "My Favorite Place"))
    want("$b/place?place-id=my-location", null, MyLocation)
    want("$b/search?query=pizza&center=40.730877,-73.997603&span=0.05,0.05", null, Search("pizza", Point(40.730877, -73.997603), .05, .05))
    want("$b/directions?source=476%20Fifth%20Ave&destination=200%20Central%20Park%20W&mode=transit", null, Trip(listOf(Spot(text = "476 Fifth Ave"), Spot(text = "200 Central Park W")), "transit"))
    want("$b/directions?destination=San+Francisco&waypoint=37.795442,-122.393624&waypoint=Pier+39&waypoint-place-id=I10&mode=driving", null,
        Trip(listOf(Spot(), Spot(point = Point(37.795442, -122.393624)), Spot(muid = 16, text = "Pier 39"), Spot(text = "San Francisco")), "driving"))
    want("$b/frame?map=transit&center=40.753035,-73.981846", "transit", Frame(Point(40.753035, -73.981846), null, null, null, null, null, null))
    want("$b/frame?map=explore&center=40.753035,-73.981846&heading=90&pitch=15&distance=10000", "explore", Frame(Point(40.753035, -73.981846), null, null, null, 10000.0, 90.0, 15.0))
    want("$b/guides", null, Home)
    want("$b/?ll=50.894967,4.341626&z=10&t=k", "satellite", Frame(Point(50.894967, 4.341626), null, null, 10.0, null, null, null))
    want("$b/?ll=40.7,-73.9", null, Place(Spot(point = Point(40.7, -73.9)), null))
    want("$b/?q=Mexican+Restaurant&sll=50.894967,4.341626&z=10", null, Search("Mexican Restaurant", Point(50.894967, 4.341626), null, null))
    want("$b/?address=1%20Main%20St&auid=123&ll=40.7,-73.9&q=Cafe", null, Place(Spot(123, Point(40.7, -73.9), "1 Main St"), "Cafe"))
    want("$b/?saddr=San+Jose&daddr=San+Francisco&dirflg=r", null, Trip(listOf(Spot(text = "San Jose"), Spot(text = "San Francisco")), "transit"))
    want("maps://?q=coffee", null, Search("coffee", null, null, null))
    want("maps:?daddr=40.7,-73.9", null, Trip(listOf(Spot(), Spot(point = Point(40.7, -73.9))), null))
    listOf("https://example.com/?q=a", "https://maps.apple.com.example.com/place?q=a", "https://example.com/maps.apple.com").forEach { val ok = MapLinks.parse(it) == null; println((if (ok) "ok   " else "FAIL ") + "not ours: $it"); if (!ok) bad++ }
    val shared = MapLinks.find("Joe's Pizza\nhttps://maps.apple/p/abc"); println((if (shared == "https://maps.apple/p/abc" && MapLinks.isShort(shared)) "ok   " else { bad++; "FAIL " }) + "short link in a shared text")
    println("MapLinksCheck " + if (bad == 0) "PASS" else "FAIL"); if (bad != 0) kotlin.system.exitProcess(1)
}
