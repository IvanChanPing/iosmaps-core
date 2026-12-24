# iOS Maps Core

An Android map app that looks and behaves like Maps on the iPhone. It draws Apple's own map data with its own C++/Vulkan engine: no web view, no
other map provider underneath.

**[Download the latest APK](https://github.com/IvanChanPing/iosmaps-core/releases/latest)** (`iosmaps-core.apk`, Android 12 or newer, 64-bit ARM).
Each build installs over the previous one, and the app offers new builds by itself.

> Work in progress and not made by, or connected to, Apple. Expect rough edges.

## Features

### Navigation
- Turn-by-turn directions for driving, with spoken instructions
- Next-turn sign with lane arrows, the turn after it, and the full step list
- Arrival time, minutes and distance left, refreshed during the trip
- Rerouting when you leave the route; other routes on the map, tap one to take it
- A camera that follows the iPhone's rules: it changes angle and distance for turns, roundabouts, ramps, highways, lane changes, slow traffic and
  arriving
- Route line and car that follow hills and bridges in 3D
- Overview, recenter, voice controls and trip details

### Directions
- Routes for driving, walking and cycling, with alternatives
- Change the start or destination to any place or address
- Avoid tolls and highways, or hills, busy roads and stairs

### Map
- Four map modes: Explore, Driving, Transit and Satellite
- Smooth zoom from the whole globe down to lanes and crosswalks
- 3D buildings, landmarks, trees, raised roads and bridges
- Flyover: photo-real 3D cities in Satellite mode
- Two fingers to tilt and turn
- Your location with accuracy ring and compass direction

### Traffic
- Live speeds on the roads, updated every 2 minutes
- Accidents, roadwork and closures as icons; tap one for details

### Trains and buses
- Transit map with subway, train, tram and bus lines in their own colours, with stations, line badges and station signs
- Tap a line to highlight it, tap a station for its departures
- Live train positions in cities that share them (Washington and Boston, for example)

### Search and places
- Search for places and addresses, with suggestions as you type
- Place cards with photos, ratings, opening hours and details; tap any place on the map to open its card
- Airport lists such as gates, food and restrooms
- Suggested places nearby, favourites, Home and Work

## Not there yet
- Turn-by-turn for walking and cycling (their routes do show)
- Traffic alerts during a drive
- Dark mode

## Privacy
The app sends diagnostic logs to the developer's server to find bugs. These can include the name of a place you navigate to.

## Code
Development happens on the [`port/rea-ui`](https://github.com/IvanChanPing/iosmaps-core/tree/port/rea-ui) branch.

| Folder | What it is |
|---|---|
| `core-app/` | The app: Kotlin and Compose screens, C++ engine in `app/src/main/cpp` |
| `core-app/navcam/` | Rust library: navigation camera, traffic, transit lines, location dot |
| `renderer-core/` | Decoders for Apple's 3D map tiles |

GitHub Actions builds every push and publishes it as its own release. What changed is in
[`core-app/CHANGELOG.md`](https://github.com/IvanChanPing/iosmaps-core/blob/port/rea-ui/core-app/CHANGELOG.md) and in each release's notes.
