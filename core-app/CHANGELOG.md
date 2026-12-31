# iOS Maps Core (core-app/) — changelog

Fresh C++ + Compose map app (applicationId com.iosmaps.core). Branch codex/native-map-build2-vulkan. Task journal:
projects/iosmaps-core/JOURNAL.md on the build box. Times UTC.

## 2026-12-31
- 2026-12-31 20:44 — The map is blurred behind the place card, and gives way to the solid card as you pull it up. Directions: "Ride 7 stops" becomes "Hide stops" with the minutes to every station, and an express no longer lists the stations it skips. Tapping a step moves the map there. Car and bike routes say what they cost or offer (tolls, congestion charge, bike lanes) and carry Apple's word for them ("Fastest", "Fewer turns"), also in the bubbles on the map, which no longer cover the pin or a stairs sign when there is room. The place card no longer shines through Directions, and no name of the map lies on the name of the open place. The selected car route is blue like the others. The card of a train line ("More" beside the departures) lists all stops of the chosen train with their times and the other lines there. The place card no longer shows a lighter rectangle inside.

## 2026-12-30
- 2026-12-30 16:00 — Public transport in Directions looks like the iPhone: time, next trains with live times, arrival and price, a row of signs of what to take, and the warnings. "Steps" opens the way on its own page. The map shows the ride in the colour of its line with its stations, and walks as dashes. The Steps page has the real logo of the operator (MTA, PATH, NJ Transit and all others), or the sign of the line when only one will do, "Transfer to the E train" where you change, disruptions in a yellow box, and "More" opens the card of the line with the next departures. On the map a station where you change shows both lines. Times refresh by themselves every 30 seconds. Entrances and exits are on the map. Stairs on a walk are round icons on the route that say which way they go; warnings stand in the card, and their height graph is flat when the way is flat. "Prefer" chooses bus, subway, rail or ferry. When you change the way to travel, the white pill bounces softly and the rows change smoothly.
- 2026-12-30 14:15 — Directions now gets everything from Apple. Public transport routes work, with the lines, stations and departure times. So do leaving later and routes with stops on the way, and GO drives past those stops. The climb of a walk or a bike ride comes from Apple too, and you can leave out ferries.
- 2026-12-30 14:30 — The glow around the Earth is lit as on the iPhone: on the regular map it is brightest at the lower left and a little dimmer at the upper right, in satellite it follows the real sun with Apple's light strength.

## 2026-12-28
- 2026-12-28 19:05 — The own icon and name of a place are now hidden under its pin also when the map has no id for them. The heading "Suggested Places" on the search page shows again; it was hidden behind the first photo.
- 2026-12-28 17:49 — The X of the search now drops the sheet to half, as on the iPhone. Delis, steakhouses and the like get the fork picture.
- 2026-12-28 17:38 — The pin has the soft shadow of the iPhone's pin under it now.
- 2026-12-28 17:16 — The picture in the pin of a place is sharp now, and the map's own icon and name no longer show under the pin. Places from the suggestions get their own picture instead of a grey one.
- 2026-12-28 17:16 — A tap on an empty spot of the map now makes the card of a place small instead of closing it. The X closes it.
- 2026-12-28 17:16 — Home and Work show on the map as on the iPhone: nothing when far out, then a small dot, then an icon as large as the others. Their pin says Home or Work.
- 2026-12-28 15:43 — The red pin of a long press now shrinks to a small icon on its spot when you tap away or close its card, as on the iPhone. Tap that icon and it grows back. A tap on an empty spot of the map now closes the card of a place.
- 2026-12-28 15:20 — Pins have the size and shape of the iPhone now (they were about 15 % too small), both on a tapped place and on a long press. The red pin of a long press grows out of the spot and sways, its small dot grows last and stays still, and nothing fades.

## 2026-12-25
- 2026-12-28 The place card now looks like the one on iPhone: light grey card with white tiles, square photos that say where they come from, Featured in Guides, and Hours, Details and Good to Know laid out the same way. The missing icons (parking, kids, pets and about 130 more) are there, the Order button is back for places that deliver, doubled rows are gone, and related places show their own icon and overall rating.
- 2026-12-26 01:30 — Offline Maps moves like on the iPhone now: when you choose a place the page drops in from the top into the small panel, the map switches to the place and the frame closes in; Cancel and Download bring the page back up out of the panel. Also: the panel shows the size of the whole map, the last lines no longer lie under Android's buttons, and letters and signs look closer to Apple's. On mobile data the Downloads setting is there before the first map, so you can allow cellular.
- 2026-12-26 01:00 — Offline Maps: larger areas now finish downloading. Before, a map with a big list of places (for example a whole New York county) stayed at "Download paused" for good. Tap the arrow on a paused map and it goes on with what is missing.
- 2026-12-26 01:15 — Offline Maps: the app no longer has a size limit of its own. You can download any area that Apple's server offers.
- 2026-12-26 00:20 — The map follows your finger more closely: every touch reaches the map at once, and finished pictures no longer wait in line before they are shown.
- 2026-12-25 23:50 — Offline Maps looks and moves like on the iPhone: its own pages for the list, the search and each map, pull a row to the left to rename or delete, and a small picture of every map. Download New Map now searches: pick a town or a street address and the map goes there with the crop frame open; you can move the map under it. Maps you already have show as a grey outline. While only saved maps are used, a small label at the top says so.
- 2026-12-25 23:50 — The zoom that goes on after a pinch now follows how fast your fingers move: a gentle pinch goes on a little, a hard one a lot, whether your fingers are close together or wide apart.
- 2026-12-25 23:25 — With battery saver on, the app and the map show at most 60 pictures a second, which uses less battery. Without it up to 90, as before.
- 2026-12-25 23:00 — While zooming, old map tiles now always stay in one piece until the new ones have faded in, the way that lagged least. The choice under Preferences > Map while zooming is gone.
- 2026-12-25 22:40 — Zooming out fast no longer leaves the buildings standing in one spot while the map around it has none; the whole screen changes together.
- 2026-12-25 21:20 — New in Profile > Preferences: Map while zooming. Choose how the map changes to other pieces while you zoom. New standard is Fade whole tiles: old tiles stay in one piece until the new ones are there, and a fast zoom skips the steps in between. The others: the way it was before, all together once every new tile is there, like Google Maps, or one by one as they arrive, like MapLibre. All of them fade.
- 2026-12-25 20:05 — Zooming on after a pinch now eases out softly, with the slow-down of Google Maps, instead of ending after a third of a second. Gentle pinches and fingers lifted one after the other go on too.
- 2026-12-25 21:00 — Trips run lighter: while you drive, each piece of the map is prepared once per picture instead of up to four times
- 2026-12-25 19:09 — Pinch with a flick: the map keeps zooming in or out for a moment and slows down, as in Google Maps. A slow pinch stops where you let go, and a touch stops it.
- 2026-12-25 20:30 — Trips: tapping GO again after ending a trip, for example when you come back to the app, finds your position again instead of staying on "Locating"
- 2026-12-25 20:10 — Trips: the blue route line stays on the road where it crosses over another road, such as a highway in a cut or a raised one. Before it sank into the bridge there, turned see-through and jumped aside
- 2026-12-25 19:30 — Closing a place: its pin shrinks back into the place's icon, a dropped pin shrinks away, as on the iPhone. Before they only faded or were gone at once.
- 2026-12-25 19:30 — The line under the search card no longer names Google; it now reads as on the iPhone.
- 2026-12-25 18:50 — Tilted and turned maps are lighter work for the phone: streets behind you and beside the screen are no longer drawn, also where the ground is raised.
- 2026-12-25 18:10 — Much less work for the phone with trees on the map: far trees are drawn simpler, trees and special buildings outside the screen are skipped
- 2026-12-25 17:50 — Offline maps, with the page of the iPhone: Profile > Offline Maps > Download New Map, draw a frame around your area and use it without internet, streets and 3D buildings included. Places in the area can be searched too. The app now also starts without internet. Directions and street addresses still need it
- 2026-12-25 18:00 — Trips: light blue arrows on the route line show every turn, bending with the road, and the next one is brighter and larger, as on the iPhone. Further out only the next turns have one, on the overview none
- 2026-12-25 18:00 — Live traffic: the two directions of a road are drawn next to each other instead of on top of each other, each on the side people drive on; close up they move to the middle of the road
- 2026-12-25 18:00 — Place names keep Apple's own distance to their icon on every side, and have the iPhone's soft shadow, which makes them easier to read on busy ground
- 2026-12-25 18:00 — Names of trails and the numbers on height lines repeat at Apple's own distance
- 2026-12-25 17:25 — Roads no longer flash dark at their edges while you zoom: the old piece of map keeps its look until the new one has faded in
- 2026-12-25 16:35 — Hiking map from Apple's own data: height lines with their heights (brown on rock, green in the woods), shaded mountains and trails. It comes up by itself while a place in one of Apple's hiking areas is open, such as Yosemite, as on the iPhone. To keep it on: Profile > Preferences > Map > Hiking map.
- 2026-12-25 16:35 — Trails now look as on the iPhone: a thin white line with a soft dark edge and a grey name.
- 2026-12-25 17:05 — Trips keep your destination and choices such as avoiding tolls, a planned departure shows the right arrival time, and a saved trip can be picked up again
- 2026-12-25 17:05 — Search, shared links and Look Around recover by themselves after a failed connection; train and bus departures refresh
- 2026-12-25 17:05 — Photos of a place stay inside the screen when you drag them, and updating the app retries and shows the complete release notes
- 2026-12-25 16:35 — The phone stays cooler while you move the map: names are worked out about ten times a second, as on the iPhone, instead of for every single picture. In between they move and turn with the map
- 2026-12-25 16:35 — Slow traffic shows on the blue route line in yellow, red and dark red, in the trip overview and while driving
- 2026-12-25 16:35 — Highway signs are sharper and drawn like the iPhone's small ones; signs like Texas farm roads have their lettering back
- 2026-12-25 16:35 — In cities on high ground (Las Vegas, Atlanta, Madrid) the 3D view stays on the spot you were looking at, with pins in the right place
- 2026-12-25 16:35 — On a tilted map, places and live trains further up the screen count as visible
- 2026-12-25 16:15 — Search shows a place at the right size: about a kilometre around a shop or restaurant, a whole park, a whole city, instead of always zooming in to a few houses
- 2026-12-25 16:15 — On a turned or tilted map the place you open is in the middle above its card, not pushed to the side
- 2026-12-25 16:15 — The pin of a place you open waits with its pop-up and swing until its spot is on the screen
- 2026-12-25 16:15 — Tapping a place on the map keeps the zoom you have
- 2026-12-25 15:45 — Less work for every picture of the map: roads and areas that are not on the screen are left out before anything is prepared for them
- 2026-12-25 15:16 — Zooming in and out costs the phone less: names it has just worked out are kept for a while instead of being worked out again at every zoom step
- 2026-12-25 15:55 — Indoor maps: zoom in on an airport, mall or station to see its floor plan with shops, gates and rooms, as on the iPhone. A round floor button (L3) appears on the left; tap it and pick another floor. Can be turned off in Preferences > Map > Indoor maps. Not shown together with standing 3D buildings yet
- 2026-12-25 15:06 — Streets are back on a turned map near special buildings like the Chrysler Building or Grand Central; build 178 left them out there
- 2026-12-25 14:58 — Things on the map fade in and out instead of popping: saved places and trip pins (the selected pin keeps its own pop-up and swing), route lines, your location, station dots, traffic icons, road markings and building outlines
- 2026-12-25 14:58 — Switching the transit map on and off changes the colours softly instead of all at once, and starting a trip no longer flashes a piece of street in the wrong colour
- 2026-12-25 14:58 — Back to 2D: the 3D buildings stay up while the map tilts down and only go once it is flat, instead of vanishing first
- 2026-12-25 14:58 — Driving a route: the map keeps moving at the car's speed instead of slowing down at every position
- 2026-12-25 14:58 — Less to draw around zoom 12 to 14
- 2026-12-25 15:00 — The whole route is downloaded when a trip starts, for the flat and the 3D map, and again when the route changes, so the map stays complete in places without signal; the files are deleted when the trip ends
- 2026-12-25 14:46 — Live traffic now shows on the map while you drive or cycle a route, as on the iPhone. Turn it off with "Show Traffic" on the trip's Map card
- 2026-12-25 14:42 — Starting a trip moves the map to your car in one smooth 1.5 second move, as on the iPhone, instead of zooming in step by step for about 6 seconds
- 2026-12-25 14:40 — Specially modelled buildings, like the natural history museum and Rockefeller Center, now also show on the flat map, seen from above, instead of an empty block
- 2026-12-25 14:40 — Less to draw while streets fade in and out, so zooming costs the phone less
- 2026-12-25 14:55 — Zooming far out no longer makes the land jump and stretch. To compare, turn off Profile > Preferences > Map > New land position.
- 2026-12-25 14:55 — Satellite: the land fades into a light blue haze towards the horizon, like on the iPhone.
- 2026-12-25 14:55 — Satellite: the distance bar at the top is white with a dark edge, so it can be read on the night side.
- 2026-12-25 14:30 — Satellite: real mountains (already in build 177). Tilt the map and the ground rises to its true height; nearer ridges hide what is behind them, and pins, routes and the 3D city models stand on the same ground.
- 2026-12-25 14:22 — Zooming is lighter on the phone: while streets fade, each piece now draws only its own part of the map instead of the whole big square, which is meant to make it smoother and cooler.
- 2026-12-25 14:03 — Streets no longer vanish for a moment near the edges while you zoom with the map turned or tilted.
- 2026-12-25 13:53 — Apple Maps links open in the app: places, searches, directions and map views. Share a link to the app, or allow links once under App info > Open by default.
- 2026-12-25 13:34 — One-way streets show small grey arrows in the direction of traffic where no arrows are painted on the road.
- 2026-12-25 13:53 — Satellite: zoomed far out, the night side of the Earth is dark with city lights, following the real sun like on the iPhone.
- 2026-12-25 13:35 — Satellite: the North and South Pole now show Apple's real photos (blue Arctic sea, white Antarctica) instead of a plain grey cap.
- 2026-12-25 13:21 — Satellite: when you zoom, the old photos fade into the new ones instead of jumping to other colours.
- 2026-12-25 13:21 — Streets no longer flash when the detailed streets appear or disappear as a whole; the earlier fix missed that moment.
- 2026-12-25 12:51 — Streets no longer flash lighter for a moment each time a new piece of the map fades in while zooming.
- 2026-12-25 12:53 — Settings that arrive with a map update are kept for good: they stay after a restart and without internet, until an update changes them.
- 2026-12-25 12:49 — The map update file now has a format number: an older app skips a file it cannot read and keeps the map it has.
- 2026-12-25 12:41 — House numbers: zoomed in close, buildings show their number. They come from Apple's own address lookup and are saved, so each area is asked only once.
- 2026-12-25 12:34 — New map data now comes from the releases page of its own update repo; the app looks at the newest release each time you open it.
- 2026-12-25 12:24 — On high ground (mountains, plateaus) the map now loads the pieces at the edges of a tilted view that it used to miss.
- 2026-12-25 12:23 — Town, street and place names now appear at the same zoom and in the same size as on the iPhone. They came one step too early, which made the map too full.
- 2026-12-25 12:23 — While a place is open, the names of towns and areas around it turn grey, like on the iPhone.
- 2026-12-25 12:23 — Streets keep their name when you zoom in: the name moves to a part of the street you can see, and long streets show it more than once.
- 2026-12-25 12:23 — Highway signs are a little smaller, and the signs of roads that share one highway stand together in a row instead of all over the map.
- 2026-12-25 04:55 — Fixed: with "Building lines" on, turning the map covered whole blocks in grey. The outlines now stay on their buildings.
- 2026-12-25 04:55 — Update files the app downloaded earlier are now deleted in every version of the app once that build is installed.
- 2026-12-25 04:20 — New switch "Building lines" in Preferences > Map: grey outlines around buildings, everywhere on the flat map. It starts switched off, because the iPhone shows no lines.
- 2026-12-25 03:46 — Less heat while zooming and turning: the compass and the scale bar no longer make the whole screen redraw with every map picture.
- 2026-12-25 03:36 — Buildings have their own colours: every house now shows its own pale tint (beige, pink, grey, light blue), like on the iPhone, flat and in 3D, and the grey outline around them is gone where Apple has its detailed city map.
- 2026-12-25 02:56 — Far fewer road signs: zoomed out there are none, then highways and parkways first, then the other roads, as on the iPhone.
- 2026-12-25 02:56 — The app has its own logo: a small map with a blue arrow.
- 2026-12-25 02:48 — Towns have a small dot when you are zoomed out, and the biggest cities a ring, with the name beside it, as on the iPhone.
- 2026-12-25 02:48 — State and country borders are drawn with long, short and dot dashes over a pale band instead of one solid line.
- 2026-12-25 02:48 — Buildings in the 3D view are lit like on the iPhone: the sun stands in the west and walls are no longer too dark.
- 2026-12-25 02:35 — Saves space: when a new version of the map, the satellite photos or the 3D buildings replaces the old one, the old saved tiles are deleted from the phone right away.
- 2026-12-25 02:32 — In the 3D view raised train tracks, bridges and slopes have darker sides, with the sun where Apple puts it, so they stand out from the street below.
- 2026-12-25 02:32 — Names keep the same free space around them as on the iPhone, so they no longer crowd each other.
- 2026-12-25 02:32 — In the 3D view the ground stays under your fingers when you drag, zoom or turn the map, also where the land is high.
- 2026-12-25 02:32 — When you close a place, the small dot under its pin fades out instead of vanishing at once.
- 2026-12-25 02:17 — New map data arrives by itself: each time you open the app it checks for a new version of Apple's map, satellite photos and 3D buildings and loads it, with no app update. 3D places you had already looked at now get the new version too.
- 2026-12-25 02:07 — Lakes and ponds lie at their own height in the 3D view, level with their shore, instead of far below the land.
- 2026-12-25 02:07 — Pieces of ground and lane lines that were left out before are drawn now, in Apple's own colours.
- 2026-12-25 02:07 — In the 3D view a tap finds the place under your finger also where the ground is high, and on a trip the camera looks at the car on the raised road.
- 2026-12-25 02:07 — The phone works much less while you stand still during directions: the map is drawn about twice a second instead of 60 times.
- 2026-12-25 02:07 — Street names stay on their street in the 3D view, also where the ground is raised.
- 2026-12-25 02:07 — Double tap, hold and slide to zoom with one finger: down zooms in, up zooms out.
- 2026-12-25 02:07 — Raised train tracks no longer have gaps where the rails dip a little.
- 2026-12-25 02:07 — Streets no longer shine through parks for a moment while the map changes zoom.
- 2026-12-25 01:23 — Train lines look like tracks close up, as on the iPhone: a line with cross ties, also on top of raised lines such as the one over Broadway in Brooklyn.
- 2026-12-25 01:05 — Zooming close to the streets no longer makes pale splinters flash up in them.
- 2026-12-25 00:54 — Double tap on the map zooms in one step, with the iPhone's own speed, and the spot you tapped stays where it is.
- 2026-12-25 00:54 — The update message now lists every change since the build you have, not only those of the newest one.
- 2026-12-25 00:41 — No more flashing around the zoom where the map changes from globe to streets: the old roads stay until the new ones are loaded.
- 2026-12-25 00:26 — Buildings keep their outlines when the map is turned. Until now only the north-up map had them.
- 2026-12-25 00:20 — Street and neighborhood names are easier to read: full capitals with space between the letters, as on the iPhone. They were about a quarter too small and too heavy.
- 2026-12-25 00:20 — The pin stands exactly on the icon you tapped, the icon under it hides, and the square shadow behind the pin is gone.
- 2026-12-25 00:20 — New switch in Preferences > Map: Place Icons turns the icons and names of shops, stations and other places on or off.
- 2026-12-25 00:20 — The picture rate now varies: up to 90 a second while you move the map, the phone's own rate otherwise.

## 2026-12-24
- 2026-12-24 23:27 — Tapping a place or dropping a pin now plays the iPhone's own animation: the pin grows out of the icon, goes a little too far and back, swings twice from side to side, and its dot pops up under it. Closing the place shrinks it back into the small icon.
- 2026-12-24 23:27 — Place cards show Apple's photos, and Call, Website and Hours at the top are filled in. Places without photos at Apple still say so.
- 2026-12-24 23:09 — Zooming: street names no longer slide back and forth along their street. A name stays on its own spot; if something else needs that spot, it fades out and comes back when you stop zooming.
- 2026-12-24 23:09 — Zooming in or out no longer makes all names fade out and in at once at certain zoom steps.
- 2026-12-24 23:09 — On phones with a faster screen the map now asks for 90 pictures a second at most, which saves battery. Phones that run at 60 stay at 60.
- 2026-12-24 22:22 — Street names no longer slide off their street while you zoom or turn the map: each name stays on its own spot, turns with the street, and fades there.
- 2026-12-24 22:22 — Zooming in: a street name keeps its place when more detail appears. If a shop or school needs that spot, the name moves a little along the same street instead of going to the other end of the screen.
- 2026-12-24 22:22 — Public Transport map: bus lines are no longer drawn all at once. Tap a bus badge under a stop's name (like M15) to see that bus. For many buses Apple's map only has the stops, so then its stops are marked.
- 2026-12-24 22:22 — Location button with location (GPS) switched off: the normal system window asks to turn it on, and then the map goes to where you are.
- 2026-12-24 21:55 — Navigation: the Back button or gesture now ends the navigation, like End Route. If a card or the turn list is open, Back closes that first.
- 2026-12-24 21:43 — Less lag close up: a big map piece is now drawn once instead of again for every square of the screen it covers. The map looks the same.
- 2026-12-24 21:43 — Zooming or panning back is quicker: map pieces that go off screen are kept for 30 seconds instead of being loaded again each time.
- 2026-12-24 21:43 — Moving the map: new pieces at the edge of the screen appear at once, without a pale strip.
- 2026-12-24 21:31 — Zooming in and out: nothing jumps any more. Roads get wider or thinner evenly with your fingers, colours change softly, and roads, ground and buildings that come or go fade in half a second.
- 2026-12-24 21:01 — Highway interchanges: the upper road now covers the lower one, also on the flat and the turned map, so you can see which ramp goes over which.
- 2026-12-24 21:01 — The round dots on top of highways are gone: they were the bridge pillars, which now stay hidden under the road.
- 2026-12-24 21:01 — Zoomed out a little, white bridge pieces no longer cover the roads.
- 2026-12-24 20:45 — Transit map: zoomed out, only the big stations have their name, like on the iPhone; the others are just a dot until you zoom in.
- 2026-12-24 19:45 — Arrows and words painted on the road now show up close, as in Apple Maps: turn arrows, STOP, ONLY, KEEP CLEAR, BUS, TAXI, bike signs and more. They use Apple's own shapes and places and lie on the road, also on hills in 3D.
- 2026-12-24 18:38 — Lane lines now use Apple's own colours, widths and patterns: thin double yellow lines instead of one thick one, dashed lines between lanes, and short dashes where a line crosses a driveway or side street.
- 2026-12-24 17:55 — Streets now take all their colours from Apple's own street files, not only the bus and bike lanes: blue-grey roads that get darker as you zoom in, white see-through sidewalks (pale green where a path crosses a park), cream blocks, softer crosswalks and faint driveways.
- 2026-12-24 17:55 — Painted road marks (the slanted white or yellow lines next to turn lanes and medians) are drawn with Apple's own pattern. They were hidden before.
- 2026-12-24 17:55 — Crosswalks and painted marks fade smoothly when they get small instead of flickering.
- 2026-12-24 16:47 — Navigation: the turn sign, the arrival card and the round buttons no longer show a lighter shape inside them.
- 2026-12-24 16:36 — Bus lanes are pink and bike lanes green, as in Apple Maps, instead of thick yellow bands; they are now also drawn on the flat map.
- 2026-12-24 15:55 — Navigation: the map takes the colours the iPhone uses while navigating. Buildings are white and the streets behind them show through a little, and green areas in detailed cities are lighter. The change is a soft fade. "Navigation Colors" in Preferences under Driving, or on the trip's Map card, turns all of it off: then nothing on the map changes when a trip starts.
- 2026-12-24 15:06 — Navigation: Add Stop now works. Search for a place, or pick gas stations, restaurants, coffee, parking, groceries, pharmacies or a recent place, look at it on a card and add it. The route then goes through it, and you can take stops out again in the arrival card.
- 2026-12-24 15:06 — Navigation: tap a place on the map while driving to see it and add it as a stop.
- 2026-12-24 15:06 — At a stop the trip waits. It goes on by itself once you drive away, or when you tap Continue. Live traffic alerts pause while a stop is still ahead.
- 2026-12-24 13:31 — Navigation: the map is now blurred behind the turn sign, the round buttons, the compass, the traffic alert, the arrival card, Voice Controls and the Map card, instead of only being tinted.
- 2026-12-24 13:31 — Uses less data: small map pieces for the Equator and the tropic lines were downloaded again every time they came into view. They are now kept.
- 2026-12-24 12:44 — Live traffic alerts while you drive, from Apple: a card and a spoken line for a crash or hazard ahead, with the distance counting down, and the map shows it together with your car. When there is a faster route, "Yes" switches to it. The card goes away by itself after 20 seconds.
- 2026-12-24 12:44 — Traffic Alerts can be turned off in Voice & Settings during a trip, or in Preferences under Driving.
- 2026-12-24 11:56 — Navigation starts in 3D, with raised buildings. The 3D switch on the trip's Map card turns it flat and is remembered; after the trip the map goes back to what it was.
- 2026-12-24 11:56 — GO now works for walking and cycling: spoken turns, rerouting and arrival, with the iPhone's own rules for finding you on the route on foot and by bike, and its walking and cycling cameras.
- 2026-12-24 11:15 — The app no longer writes or sends any logs.
- 2026-12-24 03:33 — Navigation camera: at a lane change the view drops low behind the car, almost flat over the road, as on iOS. In slow traffic on a highway it pulls out to show where the jam ends. Turns that follow each other closely are shown together.
- 2026-12-24 03:02 — Location dot: when the phone gets no new location for 20 seconds, the dot turns grey, stops pulsing and loses its compass wedge, as on iOS. It turns blue again with the next location.
- 2026-12-24 02:49 — Traffic: tap an accident, roadwork or closure icon to open a small card. It says what it is, on which street, and Apple's details with the time of the last update when there are any. Tap elsewhere, X or Back closes it.
- 2026-12-24 02:26 — Traffic: accidents, roadwork, closed roads and other warnings now show on the map as icons while Traffic is on, from zoom 11 on. They are Apple's own live reports and icons, new every 2 minutes. Up close more of them appear.
- 2026-12-24 01:49 — Transit map: tap a train or bus line to highlight it. The line keeps its colour and gets thicker, all other lines turn grey, and its stations show. A small card at the bottom names the line and its operator; if several lines share the track, tap their badges to switch. Tap an empty spot, the X or Back to end it. Opening a line from a station's departures highlights it too.
- 2026-12-24 01:20 — Map Modes > Transit: up close, stations now have the sign of their transit system (the blue M in New York, the roundel in London), their name, and the badges of the lines that stop there. Signs of all 3,518 transit systems Apple has.
- 2026-12-24 00:16 — Map Modes > Transit: train lines stay on the map when you zoom out (they disappeared below a certain zoom while their dots stayed).
- 2026-12-24 00:16 — Tap a station, its dot or its name to open its card. Shop and place icons on the map open their card too.
- 2026-12-24 00:16 — Map Modes > Transit: station names beside the dots, and shops and road names in the look iOS uses there.
- 2026-12-24 00:16 — Map Modes > Transit: lighter train-line tiles when zoomed out, so they are no longer thrown away and rebuilt while you move the map.

## 2026-12-14
- 2026-12-23 23:33 — Map Modes > Transit: the map under the lines is paler and station areas are shaded light red, like iOS.
- 2026-12-23 23:33 — Map Modes > Transit: walks between two connected stations are drawn as a white line with a grey edge, like iOS.
- 2026-12-23 22:39 — Map Modes > Transit: train and subway lines now carry their badges (the A, 7 or Q in its line colour) along the track, like iOS.
- 2026-12-23 22:00 — Transit map: stations now show on the train lines. Each line that stops there has a dot in its own colour, and interchanges get one white mark, stretched across lines that run side by side. The dots show up to about zoom 15.
- 2026-12-23 21:22 — Train and bus lines: choose Transit in Map Modes and the map shows Apple's subway, train, tram and bus lines in their own colours. Lines that share a track run side by side, split smoothly where they part, and follow hills in 3D. Station dots and line badges are not in yet.
- 2026-12-23 20:31 — The blue dot: the map shows where you are, with the iPhone's size, pulse and shadow. A soft blue wedge shows which way the phone points, and a see-through circle replaces the dot when your location is vague. On a tilted map the dot lies flat like a coin. It is hidden during turn-by-turn.
- 2026-12-23 20:16 — Live traffic: turn on Traffic in Map Modes and the roads show Apple's live speeds, from dark red (slowest) and red to yellow and green, in the iPhone's colours and widths. The lines sit on the road in 3D too and update every 2 minutes. Accident and roadwork icons are not there yet.
- 2026-12-23 18:53 — The blue route line lies on the road again in 3D instead of under the map. It goes up and down with hills, stays up on bridges, and the line and car arrow no longer look washed out where nothing covers them.
- 2026-12-23 18:23 — Navigation: the camera now follows the same rules as the iPhone. Its angle changes for turns, U-turns, roundabouts, ramps, highways, curvy roads and arriving, and it zooms so the road ahead and the next turn stay in view.
- 2026-12-23 17:37 — Live trains: open a line from a station's departures and the next train shows moving on the map, with how long ago it was seen. Tap another departure to follow that one. Only in cities that share train positions (Washington and Boston do, the New York subway does not yet).
- 2026-12-23 16:23 — Train and subway station cards find the right station, so departure times show up for more stations.
- 2026-12-23 16:08 — Searching for a street address now finds it, also when setting up Home and Work (it used to say No Results).
- 2026-12-23 16:08 — Directions: tap any stop, including Your Location, to type a different place or address. Add Stop search finds places again.
- 2026-12-23 16:08 — The search page shows Suggested Places again: popular food nearby with photo, rating and opening hours.
- 2026-12-23 16:08 — Place cards get their Apple details again (airport lists, hours, about, ratings, and train and bus departures at stations): they now come from the server the iPhone Maps app uses.
- 2026-12-23 16:03 — The app now checks for a newer build when you open it and offers to download and install it, with a list of what changed. Turn it off in Profile > Preferences > App > Check for updates.
- 2026-12-23 15:45 — Airport lists (Gates, Food, Restrooms and so on) no longer block the map: tapping a dot while a list is open opens that place right away, and the dots stay on the map.
- 2026-12-23 15:16 — The status box over the map is now off unless you turn it on in Profile > Preferences > Map > Status box.
- 2026-12-23 15:13 — Navigation no longer keeps rerouting when you start away from the road (car park, driveway): it waits until you head to the route instead of asking for the same route again and again. The arrow also no longer drives on along the route by itself while the GPS shows you off it.
- 2026-12-23 14:56 — New switch Profile > Preferences > Map > "Status box": turn it off to hide the small black status/error box at the top left of the map.
- 2026-12-23 14:56 — The location button (and other map jumps) now glide like iOS Maps: the iOS ease-in-ease-out curve, 0.2 to 1 second depending on how far the map moves, and the zoom changes smoothly instead of rushing at the start.
- 2026-12-23 14:50 — The 3D buildings, Satellite and Lanes & crosswalks switches no longer float over the map: they are in Profile > Preferences > Map (tap the round person button next to the search field).
- 2026-12-23 14:40 — The blue route line now sits on the road height like on iPhone: route heights get the same sea-level-to-GPS-height correction (EGM96) iPhone uses (about +23 m in Sweden, -33 m in New York).
- 2026-12-22 01:30 — Fixed the app sometimes staying on a blank screen at start-up: the map could wait forever for a first frame it was itself holding back. Now the map always appears.
- 2026-12-21 22:10 — Search now uses Apple Maps search, like iPhone: suggestions as you type, results as pins with the map zoomed to fit, and tapping a result or a suggested place opens its place card. Each place gets the same category icon iPhone shows for it.
- 2026-12-21 21:05 — The 3D button now only shows where iPhone shows it (cities Apple maps in 3D, like New York or Amsterdam); in places like Rehoboth Beach it stays hidden, as on iPhone. While 3D is on it stays so you can turn it off.
- 2026-12-21 20:50 — The map no longer downloads the same 3D-city coverage file up to four times at once when you open a city.
- 2026-12-21 20:30 — Pinching to zoom no longer turns the map by accident: like iPhone, the map only starts rotating once your fingers twist more than 5 to 10 degrees.
- 2026-12-21 19:55 — Less reloading while you move around: big background map pieces that are still under the screen are no longer thrown away and fetched again every half second.
- 2026-12-21 19:30 — Grass and parks in 3D-city areas (like Amsterdam) now use the same deeper green as iPhone, because the map now picks colours the way iPhone does in its 3D city look.
- 2026-12-21 18:40 — Streets and bridges no longer vanish in places like Rehoboth Beach: the map now switches to the 3D city look only where Apple marks the area as a detailed city (like iPhone), and everywhere else keeps the normal streets.
- 2026-12-21 16:16 — 3D trees are back to their right size (they had become too big earlier today, most of all in Amsterdam); landmarks like bridges keep their real size.
- 2026-12-21 15:42 — Street names are back in the 3D view: when zoomed in with the 3D button on, road names (like 7th Ave) now show along the raised roads like on iPhone, instead of disappearing past a certain zoom.
- 2026-12-21 14:59 — Fix for the new building colours: in busy areas like Manhattan about a third of the buildings still showed their old mixed tints when zoomed out a little; now every building uses the iPhone colours.
- 2026-12-21 14:42 — Less work while zooming: map pieces that were just loaded are no longer thrown away and loaded again a moment later, which kept the phone busy (and warm) during zooms.
- 2026-12-21 14:35 — 3D landmarks (bridges, towers) and 3D trees are now their real size: they were drawn too small the further from the equator you are (about a quarter too small in New York). Bridges now reach down to the water like on iPhone instead of floating above it.
- 2026-12-21 14:29 — 3D buildings now use the same two building colours the iPhone shows (light grey and cream in New York), taken from Apple's building materials instead of each building's own tint, and roofs are no longer brightened.
- 2026-12-21 14:04 — In the 3D views search pins and the location dot now stand on the raised ground, and other lines drawn on the map follow the ground too, like iPhone.
- 2026-12-21 13:56 — In the 3D views the blue route line now sits on the raised roads and bridges instead of on the ground under them: each route point uses its own height from Apple's route, like iPhone.
- 2026-12-21 13:20 — Map tiles that two map layers both need are downloaded once again, now matched by the exact tile (position, style and version), so each piece of the map always gets its own data.
- 2026-12-21 13:14 — Undone: the "download each tile once" change. It gave many map pieces the same data, so zooming in showed a different place and roads went missing. Tiles saved while it was in place are thrown away and loaded again.
- 2026-12-21 13:08 — Flyover works again: when the phone cleared the app's cache while the map was open, Flyover stopped loading and map tiles stopped saving; both now recreate their folders and keep going.
- 2026-12-21 13:05 — Fix for the faster place icons: the icon sheet now stays unpacked instead of being unpacked again every few seconds.
- 2026-12-21 13:04 — Street names on the detailed (dark grey) streets now look like iPhone: white letters with a dark grey edge, instead of grey letters with a white edge.
- 2026-12-21 12:54 — The ground on the zoomed-out globe fills in faster: ground pieces now download three at a time instead of one after another.
- 2026-12-21 12:51 — Map tiles load faster: up to 6 tiles now download at the same time instead of 3, the same as iPhone apps get by default.
- 2026-12-21 12:39 — Place icons and highway signs appear faster: each icon sheet is now unpacked once instead of once per icon (the phone was spending several seconds per session on this).
- 2026-12-21 12:36 — Behind the scenes: every frame that arrives late now records where the time went, so stutters while moving the map can be tracked down.
- 2026-12-21 12:35 — Smoother panning and zooming: working out where map names go now happens in the background instead of on the drawing step, so moving the map no longer waits for it.
- 2026-12-21 12:25 — Smoother map with lots of buildings: buildings are now drawn a few groups at a time instead of one by one (tens of thousands of separate drawing steps per second before).
- 2026-12-21 12:06 — Business names find room the iOS way: when the spot next to a place's icon is taken, the name now tries the other spots Apple allows (below, left, above, corners) in Apple's order instead of disappearing.
- 2026-12-21 15:40 — Highway shields now follow Apple's zoom rules: when zoomed out over a region, route numbers no longer cover the map — they appear only at the zoom levels where Apple Maps shows them.
- 2026-12-21 14:10 — Map names now take turns the iOS way: when names compete for the same space, the one Apple marks as more important wins, and place names appear and disappear at the same zoom levels as on iOS.
- 2026-12-21 11:30 — Fixed heavy lag when the flat map is turned with two fingers: buildings are drawn a few pieces at a time again (in their normal flat colour) instead of one draw per building, which took up to a tenth of a second per frame.
- 2026-12-21 08:10 — Trees and 3D landmarks now start at their full height above sea level (before, their base was set too low by up to a third, more the further from the equator).
- 2026-12-21 06:50 — 3D landmark models (like the steel river bridges) now stand on the raised ground in 3D instead of sinking under the shore.
- 2026-12-21 06:20 — Flat map turned with two fingers: buildings now keep their normal flat building colour instead of a patchwork of different colours.
- 2026-12-21 04:50 — The round 3D button now shows the raised ground too: with 3D on and zoomed in close, bridge decks and ramps (like the Queensboro Bridge) rise to their real height, roads come from the same raised road data, buildings stand on the raised ground and are hidden behind decks, and place names, pins and trees sit on the raised ground. Before, all of this only worked with the debug 3D switch.
- 2026-12-21 03:20 — Trees: with the map tilted and zoomed in, the trees iOS places along streets and in parks now appear as 3D trees, standing on the raised ground. Far-away trees use simpler shapes, as on iOS, so many trees stay smooth to draw.
- 2026-12-21 01:55 — With the map tilted and zoomed in, raised streets, decks and bridges now hide the parts of 3D buildings behind them, as on iOS, instead of buildings drawing on top of them.
- 2026-12-21 01:30 — Place names and pins now sit on the raised ground when you zoom in close with the map tilted, the way iOS does: they use the same height data iOS reads for each spot, so a name on a hill or a raised plaza rises with it. Street names along roads stay where they were, as on iOS.
- 2026-12-20 23:59 — Raised roads: when you zoom in close, main road lines now come from the same road data iOS uses with terrain on, so they rise with the street ground — bridge decks and ramps lift above the streets below, tunnels dip. Road names come from that data too. Labels, pins, the route line and your location dot are still flat for now.
- 2026-12-20 23:10 — Street ground now rises to its real height when you zoom in close, like iOS with terrain on: road beds, sidewalks, crosswalks, lane paint and the Queensboro Bridge deck and ramps stand at their true heights, and buildings sit on that raised ground. Main road lines, labels and the route line are still flat for now.
- 2026-12-20 21:30 — 3D buildings now sit on the ground the way iOS places them: each building part is measured from its own base, so walls no longer start above the street on sloped blocks, and tower tiers still stand on their podiums.
- 2026-12-20 20:47 — Add vertex input and dual elevation audit in Rattle.
- 2026-12-20 20:39 — Add native ground scale and mesh allocation audit in Rattle.
- 2026-12-20 20:55 — Two-finger tilt now starts reliably: the gesture is judged on where both fingers move together, so a finger that lags no longer turns the tilt into a zoom/twist.
- 2026-12-20 20:29 — Trace native context keys, stores and scalar comparisons with Rattle.
- 2026-12-20 20:19 — Add Rattle reverse slicing for native ground pipeline bindings.
- 2026-12-20 20:10 — Add optional reverse position tracing to the Rattle ground shader audit.
- 2026-12-20 20:05 — Identify callers of ground shader setup across all VectorKit function starts
- 2026-12-20 20:05 — Trace VectorKit height query branches and distinguish cycles from shared returns in Rattle
- 2026-12-20 19:57 — Add host-only Rattle tile and terrain mode checks.
- 2026-12-20 19:45 — Added four host-only Rattle scripts for ground port mapping.
- 2026-12-20 19:35 — Added a host-only Rattle audit for ground research coverage.
- 2026-12-20 18:27 — Match navigation depth to the curved street map and remove the default two-pixel lift.
- 2026-12-20 18:02 — Keep tilted route segments visible across screen edges and hide previews during navigation.
- 2026-12-20 17:29 — The navigation arrow tilts with the map. Buildings dim the parts of the arrow and blue route they cover.
- 2026-12-20 17:14 — Keep streets visible as tiles load during rotated and tilted zoom gestures.
- 2026-12-20 16:52 — Corrected route and car marker placement on tilted maps and hid the debug overlay during guidance.
- 2026-12-19 06:40 — Turn-by-turn navigation is back: tapping GO on a driving route now starts a real trip with the iOS-style navigation screen (next-turn sign with lane arrows and the "Then" row, the step list, arrival time / minutes / distance at the bottom, Voice Controls, the Map card, Overview, Recenter and the compass, Details, End Route). Routes in Directions for driving, walking and cycling now come from Apple, like iOS Maps. On the map the route is drawn in the iOS blue with the driven part grey, other routes in a paler blue (tap one to take it), traffic lights, the next road name, and the iOS car puck, and the camera follows the car tilted the way iOS does. Walking and cycling turn-by-turn is not there yet.
- 2026-12-19 04:30 — Live trips now run inside the map engine: getting the route from Apple, following your position along it, rerouting when you leave it, refreshing the arrival time every two minutes, noticing arrival and choosing which turn instruction to say all happen in the fast native part of the app. The app keeps only the phone parts: location, the ongoing navigation notification with the next turn, and the spoken voice (your chosen Gemini voice, or the phone's Google voice). The navigation screens that use this come next.
- 2026-12-19 01:30 — Pins and route lines are now drawn by the map itself, in the same frame as the map, instead of by a separate layer on top. They no longer trail one frame behind when the map moves, and the app no longer redraws a whole extra layer every frame while you pan. Route lines keep their round ends and smooth edges.
- 2026-12-18 22:42 — 3D buildings: buildings now stand up only while the 3D switch is on. Tilting the map with two fingers while it is off keeps them flat, and the landmark models and Satellite Flyover also wait for the 3D switch.
- 2026-12-18 21:50 — Roads while zooming: all parts of the map now switch their road widths and colours together instead of square by square, so neighbouring squares should no longer show two different road looks at once. The road look for the next zoom step in and out is prepared in advance. The phone log now reports, every second, how many frames still drew mixed road looks, so we can measure it on your phone.
- 2026-12-18 19:45 — Smoother map: the app you install is now the normal (non-debug) version, so the app's own code runs at full speed (the download is now called iosmaps-core.apk and still installs over earlier builds). Place names are prepared faster (the font for each word is looked up once instead of once per letter), and new names reach the screen without the app setting up fresh graphics memory for every single letter. The phone log now also records how long the graphics chip takes per frame, to find the remaining stutter.
- 2026-12-18 17:08 — Turning the map with two fingers no longer makes buildings 3D: buildings now stand up only when you actually tilt the map (or use the 3D switch); just rotating keeps them flat, like iOS. Satellite now shows flat photos when you switch it on; the 3D photo city (Flyover) appears only when you tilt.
- 2026-12-18 03:10 — Satellite now really shows the photos: switching Satellite on used to leave the old map shapes on screen over the imagery (grey land, and the 3D Flyover city only visible far away). The map is now cleared when Satellite is on, so the photos and Flyover show everywhere. Also stopped satellite, globe-ground and landmark pieces being prepared again and again while they waited to be shown.
- 2026-12-18 02:44 — Globe continent and ocean names now look like iOS: continents in wide-spaced small capitals on two lines (NORTH / AMERICA), oceans in spaced italics one word per line (North / Atlantic / Ocean), using Apple's own letter-spacing and line-height settings.
- 2026-12-18 01:45 — Globe hill shading: mountains, ridges and valleys on the zoomed-out globe now catch Apple's daytime sun and sky light by their real slope (iOS's own terrain normals), instead of every spot being lit as flat ground. Subtle at globe zoom, exactly as iOS draws it with terrain mode off.
- 2026-12-18 01:12 — Flyover: in Satellite mode, tilt or turn the map with two fingers (zoomed in to city level) and Apple's photo-real 3D city appears — buildings, bridges and trees from Apple's Flyover data, loading in around you with a short fade, coarser versions standing in while the detailed ones arrive.
- 2026-12-18 01:30 — New "Satellite" switch: shows Apple's satellite photos instead of the drawn map (flat, tilted, turned and on the globe). Where a photo is still loading, a lower-detail photo of the same spot fills in until it arrives.
- 2026-12-18 01:00 — Famous landmarks now stand in 3D when you tilt the map, with Apple's own models and photo textures (CN Tower, Statue of Liberty and the other iOS landmark models), next to the 3D buildings.
- 2026-12-18 00:40 — The globe is now lit by the sun like iOS: land and ocean colours get Apple's daytime light (sun from the south-west, soft grey sky light), computed in proper linear colour, so the globe's greens and blues match iOS instead of looking flat.
- 2026-12-18 00:20 — The North and South Pole now show Apple's own polar ground on the globe (sea ice and polar water from Apple's polar tiles) instead of a flat painted cap.
- 2026-12-17 23:45 — 3D buildings in the tilted view: when you tilt or turn the map close in, buildings stand up with their real heights in proper perspective (walls and roofs hide each other correctly) instead of disappearing.
- 2026-12-17 23:30 — Two-finger tilt and turn, like iOS: move two fingers up or down together to tilt the map (up to 35 degrees when zoomed out, 60-75 degrees close in, with a small stretch past the limit that eases back), and twist two fingers to turn the map around the point between them (once zoomed in past country level; zooming far out turns it back to north). Dragging and flinging follow the ground under your finger while tilted or turned.
- 2026-12-17 22:59 — Globe names are back in their real places: ocean and continent names no longer land on Antarctica or in the southern ocean when you turn the globe (every globe name was being placed as if its map piece covered the whole world).
- 2026-12-17 22:57 — Map tiles past the first zoom levels are prepared faster: the extra cutting that keeps areas smooth on the curved globe now shrinks with zoom (like MapLibre's globe), instead of cutting every tile into 64 x 64 pieces.
- 2026-12-17 22:33 — The zoomed-out globe now shows Apple's own land and ocean colours, like iOS: green land, sandy deserts, white ice, light blue shallow seas and darker blue deep ocean that follows the real sea floor (from Apple's 3D ground data and colour materials). Shading and the polar caps come later.
- 2026-12-17 21:58 — The dashed tropic and polar-circle lines on the globe now keep the same dash size and thickness everywhere, instead of thick dashes on one side and tiny dots on the other; roads and other lines on the globe also keep a steady width.
- 2026-12-17 20:33 — Globe names stay on their places while you drag: they no longer fly off to the wrong part of the world and vanish; names on the far side hide until they come back round.
- 2026-12-17 20:22 — The zoomed-out globe now shows the continent and ocean names (North America, North Atlantic Ocean, Africa ...) sitting on the globe and upright on screen, like iOS; names on the far side are hidden.
- 2026-12-17 20:13 — The zoomed-out globe now shows the Equator as a thin solid grey line and the tropics and polar circles as dashed grey lines, like iOS (from Apple's own map data, only while the globe is shown).
- 2026-12-17 19:58 — The zoomed-out globe no longer shows thick pink country borders: like iOS, the map style hides them at the farthest zoom levels and they appear again as you zoom in.
- 2026-12-17 19:17 — Dragging the zoomed-out globe north or south no longer makes it bigger: the camera keeps the same distance from the Earth while the globe turns, all the way to the poles, and the zoom shown on screen stays the same.
- 2026-12-17 18:39 — The zoomed-out globe now sits in space like iOS: a thin light-blue glow around its edge and 10,000 stars (Apple's own star map) behind it, using the map style's sky colours.
- 2026-12-17 18:27 — Dragging up or down on the zoomed-out globe was limited to the iOS flat-map edge (about 25 degrees from the equator on an iPhone, 43 on this phone); the globe still grew while dragging (fixed in the next entry).
- 2026-12-17 17:00 — Flick the map and it keeps sliding, then slows to a stop (using the same slow-down as iPhone scrolling lists, UIScrollView's normal rate); touching the map again catches it.
- 2026-12-17 01:40 — Land and water on the globe are now drawn the way iOS draws them, as solid shapes: no more blue patches on land (South America), no beige wedges or thin beige lines in the ocean, and no ring round the North Pole. Map tiles take a little longer to prepare the first time and are saved again once.
- 2026-12-16 23:55 — The zoomed-out globe now shows its land and water fully: areas no longer break into straight-edged wedges, land is no longer black, and the far north is no longer a black hole.
- 2026-12-16 21:10 — Zooming far out now turns the map into a globe, like iOS: below about zoom 13 the map is drawn on a round Earth (bent the same way iOS bends it), with black space around it. You can zoom out until the whole Earth fits the screen, and dragging spins it round, including across the date line. For now the globe has no place or street names, no detailed street paint or buildings, and no stars or glowing edge yet; those come next. Android build and emulator check pending.
- 2026-12-16 04:12 — Fixed a crash while zooming and panning: the app no longer throws away its own copy of each letter after putting it on the graphics chip, because a letter could be needed again after its slot was reused (this undoes one of yesterday's memory savings, about 4.7 MB).
- 2026-12-15 18:51 — Fixed a crash in the automatic test: the threads that prepare map names now connect to Android's Java side once and stay connected, instead of connecting and disconnecting for every tile. Disconnecting while Android was recording a performance profile crashed the app.
- 2026-12-15 16:28 — While streets fade in or out (the half-second fade when zooming), road junctions should no longer turn darker than the rest of the road: where two road pieces overlap, only the top one is drawn, so the whole road fades as one sheet. Base map tiles still appear at once, and nothing changes when no fade is running.
- 2026-12-14 17:00 — Test checks updated for the memory and lettering changes: the app now writes a line for every map piece it drops from graphics memory, so the automatic map-coverage check can follow which pieces are still loaded instead of refusing any run where pieces were dropped; the lettering test now checks small capitals instead of the old plain-capitals rule.
- 2026-12-14 16:24 — Uses less memory: map pieces far from the screen are dropped (they reload from the phone's storage, not the internet), label text is kept only for the current zoom, unused text-image pages and the app's own copies of letter images are freed, the depth-stencil buffer no longer needs its own memory on phones that support that, and the app frees memory when it goes to the background.
- 2026-12-14 16:24 — Map names now use iOS's lettering: street and neighbourhood names are drawn in small capitals (as iOS does) instead of plain capitals, letter spacing follows the text size the way SF is designed for small text, and water names (lakes, rivers, reservoirs) use Apple's italic SF instead of Android's Roboto.
- 2026-12-14 13:41 — Buildings show again in low-lying areas (for example around Norfolk and Virginia Beach). Apple's data gives buildings there a ground height of exactly 0, and the app was treating that as broken data and dropping every building. Now only tiny 1 m stray fragments are dropped. Buildings already saved on the phone are rebuilt once. Android build and tour pending.
- 2026-12-14 11:37 — Detailed street markings (lanes, crosswalks, street surfaces) and buildings now fade in over half a second when they first appear as you zoom in, and fade out the same way when they go away. iOS doesn't do this; it was asked for. Android build and tour pending.
- 2026-12-14 11:37 — The map sends fewer drawing commands per frame: it no longer repeats a setting the graphics chip already has. On the test emulator each command cost a memory allocation in its driver. Android build and tour pending.
- 2026-12-14 05:16 — Less memory held at startup, done the iOS way: the place-icon sheet and the road-shield pictures now stay compressed (about 2.3 MB) instead of being fully unpacked (about 22 MB), and each icon or shield is unpacked only the first time it is drawn, as iOS does with its icon pack. A new check makes sure every icon and shield comes out exactly as before. Android build and tour pending.
- 2026-12-14 04:11 — Place names now get their iOS look for real: the app loads places from Apple's newer place tiles (the ones iOS uses), which carry each place's kind and popularity. With them, place names match the iOS map styles, so the icon-coloured names and two-line wrapping from the previous change finally apply (before, no place name matched any style and all stayed grey on one line). Android build and tour pending.
- 2026-12-14 03:18 — POI names now look like iOS: each place name takes its ink from its icon (orange for food, blue for transit and so on, darkened the way iOS does), street and neighbourhood names are in capitals where the iOS map style says so, and long place names wrap onto two balanced lines ("230 Fifth / Rooftop Bar"). Android build and tour pending.
- 2026-12-14 02:39 — Less memory churn while the map loads, done the iOS way. Map text is now drawn into the same reused buffers every time (like iOS does) instead of fresh ones per letter, using the iOS distance method for letter edges, and roof shapes reuse one memory pool per worker. The last profile showed about 14 GB of throwaway allocations per tour, mostly from these two. Android build and memory re-profile pending.

## 2026-12-13
- 2026-12-13 21:35 — Map tiles now appear at once, the way iOS does it (iOS has no timed tile fade; names, icons and buildings keep their own fades). The full-screen fade copy is gone: up to 22.5 MB of graphics memory and an extra drawing pass while tiles faded. CI now fails if a timed tile fade comes back. Android build and tour pending.
- 2026-12-13 20:51 — Source candidate prepares font variants only for demanded zoom rows while sharing visited shapes, reuses ranked label candidates/interpolation storage, batches compatible name/icon ranges across units without reordering, refines building culling, and shares identical draw/bounds/grid payloads across four retained zoom keys. Actual captured-building host verifier passed41,184cases; candidate visits19,859,040->630,720 and tested draw payload466,752->116,688bytes. Canonical CI includes this real-source check. Android build/UI/phone timing comparison pending; no new APK.

## 2026-12-12
- 2026-12-12 21:12 UTC — Replace repeated road-prefix scans with cumulative-distance upper_bound; preserve exact road layout across6825cases including42captured paths. Long-road host stress262141us to31281.9us; existing content checks pass. Host results only; Android/phone execution awaits build authorization, Build45 unchanged.

## 2026-12-11
- 2026-12-11 23:42 UTC — Source candidate replaces retained word pixels with API31+ real glyph/font identity, bounded frame LRU, fence-safe atlas retirement and pinned EDTAA3 RG8 coverage/SDF; API29-30 keeps bounded MeasuredText whole-run compatibility. Preserve artwork/fonts and minSdk29; compilation and runtime acceptance await owner relay Actions.
- 2026-12-11 23:42 UTC — Review3/5/6 move asset hashes to CI, parse appearance JSON once and apply case inside shared producer shaping. Source-only parsing/size/whitespace checks passed; no new compiled artifact or release.
- 2026-12-11 23:42 UTC — Correct requested-family fallback readiness/drawing to manifest source availability after build34 CI48888732253 failed only gesture coverage; preserve original thresholds. Build34 tour107/352 identities and0still drops are historical results; the corrected glyph/coverage candidate is not runtime-accepted.
- 2026-12-11 22:07 UTC — Source candidate replaces translated label owners with fresh spec-driven shared RG8 text, process word cache and core-load font/asset boot; compilation/render acceptance awaits owner relay and Actions.
- 2026-12-11 22:07 UTC — Integrate original Apple POI/category artwork and shield backgrounds with separate RG8 route captions; retain890shield IDs/761unique crops and explicit unavailable variants, without a worldwide/pixel parity claim.
- 2026-12-11 22:07 UTC — Preserve libtess2 Include paths for CMake and host CI compilation after run48865648673 stopped before APK/tour; no new compiled or runtime result claimed.
- 2026-12-11 20:07 UTC — Candidate after fd9215b: present complete place layers together, retain GPU tiles through Surface recreation, and measure visible-demand waits through actual presentation.
- 2026-12-11 20:07 UTC — Add a remembered Kotlin “Lanes & crosswalks” switch that changes draw visibility immediately; port app text helpers to Kotlin and correct road-name visibility and per-building raster bounds.
- 2026-12-11 20:07 UTC — Add source73 compact3D roofs, courtyard walls and upper tiers with a remembered3D view control; reuse libtess2 and meshoptimizer, keeping flat and solid geometry in one cached tile buffer.
- 2026-12-11 20:07 UTC — Extend Actions with real option/recreation/3D captures and submitted-content gates; correct valid-empty buffers, asynchronous offline setup and stale gesture nodes. Candidate awaits compilation and tour acceptance; CI32 failed runtime checks after publishing build32.
- 2026-12-11 17:28 UTC — Candidate retains source road/place labels, text/locales/attributes/rank/minimum zoom with shared compact paths and atomic cache persistence; adds source/CI fixtures and corrects the tour's scroll-event wait while preserving the exact physical gestures, phases, still checks and thresholds. Adds bounded native wall-stage timing through the existing uploader. Candidate awaits Actions; visible label drawing and2D/3D buildings remain unfinished. The preceding build30 CI failed at the900s tour timeout; no new candidate release or green CI is claimed.

## 2026-12-10
- 2026-12-10 22:13 UTC — CI now reaches exact tour zooms and distinguishes new Apple tile generations from unnecessary same-version downloads; Home/resume also checks built-tile reuse.
- 2026-12-10 21:38 UTC — CI now measures long map sessions and keeps all scenario results even when one fails.
- 21:30 — Each map tile is now built once and kept: it is stored on the phone in a compact form, about a third of the
  previous size, so coming back to an area or zooming back out shows it again straight from storage, with no new download
  and no rebuild. Zooming no longer rebuilds tiles (only their colours and widths are recomputed, in the background), and a
  tile stays on screen until its replacement is ready. Fixed: while the map was held still, a newly arrived tile in one
  corner could make the tiles covering the other corners disappear. Loading from storage no longer waits behind downloads.
  The app now also reports, once a second, how many tiles were dropped from the screen, blank areas, memory, CPU and phone
  temperature status, so problems can be found from its log.
- 20:40 — Fixed a bug that could crash the app while you move or zoom the map quickly (the list of tiles waiting to load could be read past its end once some of them were no longer needed).
- 20:05 — If the app closes unexpectedly, the next time you open it it quietly sends the crash report to the developer, so crashes can be found and fixed without you doing anything. CI now also hammers the map with fast pinches and flings to catch crashes before a build reaches you. The app's log is also much smaller (repeated lines are now counted instead of sent one by one).
- 19:30 — Every new build of the new app now shows up on the GitHub Releases page as its own download ("iOS Maps Core (new app) build N"), next to the old test app's releases.
- 19:40 — Slice 3a: the map moves. Drag with one finger to pan and pinch with two to zoom; the app works out which
  Apple tiles cover the screen (Apple's own tile size, zoom and coverage rules), fetches them on three background
  workers, and draws every visible tile, showing a nearby bigger or smaller tile until the right one arrives. Frame
  times are logged once a second. CI now runs a real pan and pinch on the emulator and checks the camera, the new tiles
  and the frame-time lines. Not yet: rotation, tilt, fling, fractional style zoom, prefetching.
- 18:25 — CI times stylesheet parsing and scene building for the previous (a71475c) and current style/scene code on the same runner, to tell a real slowdown from a slow emulator.
- 17:58 — Astra stage review #3 fixes for slice 2: see-through roads and borders no longer get darker where their
  segments overlap (each one is masked first, then coloured once); separate areas are no longer merged into one fill, so
  overlapping areas keep their own holes and transparency; Apple's client attributes replace the tile's own values
  instead of being added twice; a road with no extra casing width still gets its casing; a new manifest that names a
  different stylesheet loads that stylesheet; the stylesheet reader now has size and work limits so a broken file is
  rejected instead of exhausting memory. CI now runs a small hand-built stylesheet through the real style and scene code
  and checks every built scene's style log separately.
- 18:10 — Slice 2: the map takes its look from Apple's own stylesheet. The app downloads the stylesheet the manifest names
  (SHA-1 checked), matches every area and road to Apple's style for it, and draws Apple's fill colours, road casing and widths
  in Apple's order. Roads now come from Apple's road tiles (style 20). Still flat, one tile, no camera yet.
- 17:20 — Astra stage review #2 fixes: decoded vertices are freed once on the GPU (only the raw tile bytes are kept; a new
  screen surface rebuilds them); repeated server refusals fetch a fresh manifest and token instead of retrying forever;
  curve expansion has a point budget; a broken first base-tileset record is an error; upload time, buffer count, memory kept
  after upload and time to the tile's first frame are logged and checked in CI; the CI tile check must compare every tile.
- 17:00 — Network requests now ask for and decode gzip: an Apple map server sent a tile compressed without being asked
  (CI run 48589646118), which the app could not have read. The CI tile check decodes the same way and counts such responses.
- 16:30 — Slice 1's copied files rewritten fresh (user rule: old app = facts only, never code). `engine/apple_client|crypto|url`
  and `native_tile` removed; `apple_tiles.cpp` (manifest -> base tileset, auth, tile request; BoringSSL for SHA-512/HMAC/Base64)
  and `vertex_pool.cpp` (tag-20 vertex chapter + Apple's curve flattening) written from the journal's FACTS SPEC. Dropped
  because no slice uses them yet: satellite signing, per-style server pause, disk-cache naming, Java URL/UTF-8 parity.
  New CI step "Check the fresh tile code against the facts and slice 1": Python rebuilds the request from the facts and
  compares; the new decoder must match slice 1's copy (ceeb5a3, fetched only inside the check) byte for byte on 9 real
  Apple tiles (styles 1 and 20) and on a synthetic curve tile (no real tile carries curves today).
- 15:52 bc1387f — CI also runs when `.github/scripts/core_*.py` changes.
- 15:40 ceeb5a3 / 5cd0a78 — single admission gate for network retries (resumed + ordered seq in the log); CI recovery
  scenario (Airplane mode via Settings UI, screen off, back to app); wait for first-boot setup before pressing Home.
- 15:29 d6c62d4 — retries only while the activity is resumed (onResume/onPause).
- 15:26 18f9d17 / 9f0e61a — transient failures retried until they succeed (back-off 1,2,4,8,15 s, woken by network
  changes); typed retryable curl errors.
- 15:10 62f91c8 — CI acceptance check from the app's own log (tile frame before and after resume, no errors).
- 15:05 a2d7041..b16e57a — slice 1: one Apple tile (14/4823/6158) fetched with libcurl/BoringSSL, decoded, drawn with Vulkan
  in a Compose SurfaceView; logs auto-upload to the box.

- 2026-12-11 18:17 UTC — Candidate draws road names and place labels using the maintained Android text platform and reused Apple-specific appearance, road-chain and collision helpers. Shared bounded text storage keeps shaping off the UI thread; new Actions compilation and rendered acceptance are pending.
- 2026-12-11 18:17 UTC — Candidate adds Apple2D building roofs and outlines from existing topology, preserving courtyard holes with compact geometry and independent source/cache coverage. Prior build31 passed CI; these candidate changes are not a released or rendered result.

## 2026-12-12
- 2026-12-12 00:35 UTC — Source candidate raises minSdk to31, removes29–30 compatibility and managed whole-run text, and keeps one glyph/colour path with typed thermal release. Existing assets, fonts, signing and workflow remain unchanged.
- 2026-12-12 00:35 UTC — Source candidate adds SurfaceHolder.Callback2 redraw tickets completed only by subsequent current-generation native presentation; supersession, detach and errors release waits. Add four immediate physical-toggle captures and original-pixel acceptance rejecting more than99% black, retaining moving/recreation/still coverage and actual build35 bad-PNG provenance.15source owners parsed and diff checks passed; compilation and rendered correction await owner relay Actions. Prior build35 passed CI but contains two black recreation captures; no new APK or release is claimed.

- 2026-12-12 01:23 UTC — Build36/9e6103c attempt2 compiled production/instrumentation and passed every CI step with unchanged Compose2.4.0 and minSdk31; actual3D moving PNG remains flat RGB48, so green CI is not visual closure. Prepare attach-scoped window pre-draw ordering after Android transparent-region update, stale-generation guards and background framework completion; retain2D footprints when oblique tiles lack solid chunks. Add any-colour>99% flat-frame acceptance for all toggle/moving/still dense-street controls and original build36 grey-PNG provenance, preserving black regressions/full tour. Six source owners parse clean; current correction compilation/rendered acceptance await owner relay Actions. No new candidate APK, dependency/version/SDK/font/asset/workflow/manifest change, local build/test/install, commit/push or finalize.

- 2026-12-12 02:40 UTC — Source candidate adds joint tile-family fades over the existing map in both zoom directions; current compile/render acceptance awaits relay Actions.
- 2026-12-12 02:40 UTC — Source candidate adds unit name/icon/shield show/hide fades with retained geometry; current fade/runtime acceptance awaits relay Actions.
- 2026-12-12 02:40 UTC — Source candidate gives POIs their own matched styles instead of city sizing; the full typography request remains partial.
- 2026-12-12 02:40 UTC — Source candidate uses source halo widths beneath label fill in physical pixels; current compile/render acceptance is pending.
- 2026-12-12 02:40 UTC — Source candidate corrects Android compact/heavy/black system-face mapping; noSF fonts added and case/tracking remain unresolved.

- 2026-12-12 03:12 UTC — Snap completed label fades to their native progress endpoints so later reversals start from the completed state.
- 2026-12-12 03:12 UTC — Apply Apple's published SF Pro tracking by source point size using Android system fonts and shared glyph images.
- 2026-12-12 03:12 UTC — Preserve source-authored U+001E caption paragraphs through shaping and rendering.
- 2026-12-12 03:12 UTC — Correct the fade reversal fixture and add source-byte-checked caption-order and locale-break policies; automatic caption placement and wrapping remain in progress.

- 2026-12-12 03:57 UTC — Source candidate gates the first Activity/recreation frame before asynchronous preferences, releasing through the existing map/UI-ready callback so map and controls can appear together; compilation and rendered correction await owner relay Actions.
- 2026-12-12 03:57 UTC — Reporter accepts existing fade/appearance receipts for the exact tour PID by correcting the string/integer boundary; native tag and all acceptance gates remain unchanged.
- 2026-12-12 03:57 UTC — Add a main-entry integration fixture covering the PID/tag boundary and missing receipts; source syntax/whitespace checks passed, fixture execution awaits Actions. Existing CI39 release core-48923856099-1-f5be1fb remains the only artifact.

- 2026-12-12 04:48 UTC — Source candidate groups adjacent same-material label quads into indexed draws within each label, preserving geometry, painter order and fades; adds actual command counters and ordered equivalence fixtures.
- 2026-12-12 04:48 UTC — Compilation and full-tour budget acceptance await owner Actions; existing thresholds, TourTest and 900s deadline remain unchanged. No new FPS or completed deadline correction claimed.

- 2026-12-12 12:11 UTC — Source candidate adds four correlated renderer stage timings from the same worst-record frame through the existing bounded automatic uploader. Source parse/interval/whitespace checks pass; compilation, APK and runtime delivery are unperformed, and zoom-lag correction remains incomplete. Scoped finalization withheld because the launcher requires root-filesystem writes and local merge.

- 2026-12-12 12:15 UTC — Renderer timing source committed as 5f6613de31f3823d7008780ff85a5c18611512ff through supported scoped finalize with mounted storage and local merge disabled; supersedes the earlier withheld-finalization note. Only two renderer source paths committed; existing dirty changelog remains outside that commit. No build or runtime result claimed.

- 2026-12-12 12:26 UTC — Build42 released from renderer timing commit5f6613de31f3823d7008780ff85a5c18611512ff in Actions48973046191: build, native host checks and publication passed; full emulator suite still in progress at12:26. Release core-48973046191-1-5f6613d APK downloaded and signature-checked by parent; SHA256 2f5d095449585b0f3c9bbc04ac2db05e47b2d6c83e668a742581ab7625f74df8,37991932 bytes; canonical top-level copy byte-identical. Automatic correlated timing delivery observed from emulator only. Phone pinch/zoom performance untested; lag correction incomplete. Generated APK is not committed because it exceeds user1MB generated-data limit.

- 2026-12-12 13:07 UTC — Geographic label source correction committed as59afb23a7bbfa61657e477976bf418e4e6379888: retain matched style sizes/colours and attributes, with Android appearance cases4961/6632 added. Parent source parsing, asset fixture and whitespace checks passed; Android compile/tests and rendered correction unperformed. Road clarification and lag optimization remain incomplete. Bookkeeping finalize unexpectedly included preexisting dirty changelog because edited-list creation failed; no push.

- 2026-12-12 13:17 UTC — Source candidate separates detailed land cover from the road pass and draws it before footprints/roads within each fade cohort, preventing green cover from painting over roads in the exact style58 tile17/38676/49274 host regression. Regression failed before and passed at style zoom16–19 after correction; existing detail suite, C++ parsing, YAML/source-order and whitespace checks passed. Host-only compilation; Android build and phone zoom-transition acceptance pending authorization. Lag optimization remains incomplete.

- 2026-12-12 13:20 UTC — Source candidate positions POI captions from the existing visible-badge diameter instead of shadow-padded bitmap width, preserving the3pt gap, original shadow and shield handling. Parent source parsing,365 actual icon metrics across five densities and whitespace checks passed; Android build and phone-rendered correction await authorization. Lag optimization remains incomplete.

- 2026-12-12 13:33 UTC — Build43 released from44187e08f076d79194fd1bf304c8dd7633687e36 with geographic text sizing, land-cover road occlusion and icon-caption gap corrections. Actions48979392537 passed native host checks including --road-cover, APK build, publication and KVM; full emulator suite and phone appearance/acceptance remain pending. Release core-48979392537-1-44187e0 APK is37992316 bytes; parent verified SHA25628a1a1db86abad401884cc9509fe58a41d64aa3df8aaddb1198964509689321c, fixed signing certificate and canonical top-level byte equality. Build43 evidence retained at the build box; generated APK is not committed under user1MB limit. Original lag optimization remains incomplete.

- 2026-12-12 13:46 UTC — Source candidate uses retained raw SF UI variable font axes for upright default map labels instead of Android substitute horizontal scaling; other named/italic/rounded routes remain unchanged. Axis probe/source parsing passed; Android TextRunShaper width60/weight600 regression and rendered acceptance await authorized Actions build. Raw source asset SHA256 c90833e656f07657d970145962608d3f96d8ac69287ca536daab17f38d614e00,7872452bytes; no new APK or full iOS fidelity claim.
- 2026-12-12 13:46 UTC — Source candidate replaces repeated4096-slot label-quad scans with a fixed16KiB lowest-free-slot min-heap. Host regression passed20000 transitions with exact slot-index parity plus existing glyph/SDF suite under -Wall -Wextra -Werror. Phone frame gain unmeasured; original lag correction and map recording cost remain incomplete. Android build/runtime acceptance pending authorization.

- 2026-12-12 14:11 — Building visibility uses the iOS4x4 spatial selection before detailed batch preparation; exact visible order passed3072 real-tile cases and3072 synthetic cases. Source grid/header/renderer/content_check changed. No Android/APK build or phone speedup measured.

- 2026-12-12 16:14 UTC — Build44 APK delivered from e1ad801f00e1afe574abb230ce14e11af4b6d637 (grid ad517792971146821d2c526711062db590c3103a; font48c80f2a2c7b299407c803b1572d2b4a303c5f5b; heap e1ad801). Actions48995378602 attempt1 passed native/host checks, APK build, publication and KVM; full emulator outcome and phone visual/smoothness acceptance remain pending. Parent verified public HTTP200,41790299bytes, SHA256 db7c02263506ae0ac50cddc840a9adf7bcc598525fc6ff80fc5c08b2ea56f2fa, CI/GitHub digest equality, fixed signer, bundled SFUI.ttf source hash and both native ABIs; canonical top-level APK byte-identical. Release: https://github.com/IvanChanPing/iosmaps-native-test/releases/download/core-48995378602-1-e1ad801/iosmaps-core-debug.apk . Evidence: the build box. Original lag correction remains incomplete; no local Android compile or TextContractTest/tour success claim. Generated APK excluded under1MB limit; this delivery entry is pending on-box only, without another source commit/build trigger.

- 2026-12-12 16:25 UTC — Build44 failed user loading acceptance. Source correction stores ttf/otf/ttc assets uncompressed, derives exact upright axis variants from one base Font and reuses resolved weight/width faces, preserving fallback and other font routes. Packaged font-FD and shared-source/axis/advance assertions added to existing Android contract; startup exception stack uses existing bounded automatic logging then rethrows. Parent Kotlin/KTS parsers and diff checks pass (exec1fcb3c), full diff/owner review completed (exec88fcf8); Android compilation, font tests and startup recovery await authorized Actions. No phone loading or smoothness correction accepted yet.

- 2026-12-12 16:58 UTC — Build45 verified loading recovery from source36144b9cf49c63368288b76e6dc23191dc610b27: Build44 emulator stack proved Font.Builder.createBuffer allocation OOM at192MiB heap; shared mapped Font clones and12uncompressed font assets remove that accepted regression. Actions48997520191 passed native/platform checks, Android font contract OK(1test), and all four actual UI scenarios; parent inspected map captures. Public APK46091803bytes, SHA25625bc42b1108bf1ca91191c1b5234a3e3845e55f3631110f4ed591404e620ea57, fixed signature and canonical top-level byte equality verified. Release: https://github.com/IvanChanPing/iosmaps-native-test/releases/download/core-48997520191-1-36144b9/iosmaps-core-debug.apk . Evidence: the build box . Phone CPH2583 loading/smoothness awaits ordinary use and automatic uploads; no phone FPS/full iOS pixel-parity claim. Generated APK excluded under1MB limit; no new build/push or administrative commit in this bookkeeping pass.

- 2026-12-12 18:30 UTC — Reuse five label placement scratch vectors within each layout in core-app/app/src/main/cpp/label_gpu.cpp, clearing before each candidate and releasing at layout exit. Parent parser signatures and diff check pass; host glyph suite passes20000slot transitions/9692830reference visits and glyph policy/SDF checks. Helpers do not execute full Vulkan prepare; Android compilation, UI acceptance and phone performance remain pending. Build45 delivered APK unchanged; overall phone smoothness ACTIVE / INCOMPLETE.

- 2026-12-13 01:34 UTC — Build46 acceptance and APK delivery from0d338617d197151cdd2333be4c2c8af2adb08e72: Actions49048977673 all steps success (27m41s); TextContractTest OK(1 test,0.651s), TourTest OK(1 test,766.413s), all4actual UI scenarios and startup/recovery/gestures/cache checks success. Parent inspected rendered map captures. Public HTTP200/46092187bytes/SHA256 c958700e0cf4fc2593ea53e83624abeca00fd6053faaf968416418024aac8ece, release checksum/asset digest, fixed signer,12uncompressed fonts/both ABIs and canonical top-level equality passed. Release: https://github.com/IvanChanPing/iosmaps-native-test/releases/download/core-49048977673-1-0d33861/iosmaps-core-debug.apk . Evidence: the build box . Host6825exact road cases passed; host stress figures are not phone measurements. CPH2583 loading/smoothness awaits ordinary use and automatic uploads; overall phone smoothness INCOMPLETE. No source code change; generated APK excluded under1MB Git limit.
