# Rebuild Guide

How this map works, and what you need to know to build your own or move it to another platform.

It starts with the big picture and goes into finer detail section by section. A person can read it from top to bottom. An AI can jump to one
section, because each section stands on its own and every number is written next to what it belongs to.

**Words used all the way through**

| Word | Meaning |
|---|---|
| Tile | One square piece of the map |
| Tile kind | Which sort of data a tile holds: roads, buildings, photos and so on. Apple numbers them and calls the number "style". This guide says "kind", so it is not mixed up with the stylesheet |
| Version list | The file from Apple that says which tile kinds exist, where they are and which version is current (Apple: "resource manifest") |
| Stylesheet | The file from Apple that says what everything looks like |
| Material | A small file from Apple with the colour or pattern of one surface, such as a bus lane |
| Point (pt) | A screen unit that is the same size on every phone. Pixels = points x screen density |
| **App's choice** | Something this app does that the iPhone does not do, or does differently. You are free to choose something else |

## Contents

**Start here**

- [Use the ready-made engine](#use-the-ready-made-engine)

**Basics**
1. [The whole thing in one page](#1-the-whole-thing-in-one-page)
2. [What you have to bring yourself](#2-what-you-have-to-bring-yourself)
3. [Where each piece of data comes from](#3-where-each-piece-of-data-comes-from)
4. [The layers](#4-the-layers)
5. [What is drawn on top of what](#5-what-is-drawn-on-top-of-what)

**Getting the data**

6. [The version list](#6-the-version-list)
7. [Asking for a tile](#7-asking-for-a-tile)
8. [Zoom numbers](#8-zoom-numbers)
9. [The tile format](#9-the-tile-format)
10. [The stylesheet](#10-the-stylesheet)
11. [Materials](#11-materials)

**Drawing the map**

12. [Land, water and roads](#12-land-water-and-roads)
13. [Detailed streets](#13-detailed-streets)
14. [Buildings, landmarks and trees](#14-buildings-landmarks-and-trees)
15. [Height](#15-height)
16. [Names, icons and road signs](#16-names-icons-and-road-signs)
17. [The globe](#17-the-globe)
18. [Satellite and Flyover](#18-satellite-and-flyover)
19. [Traffic](#19-traffic)
20. [Trains and buses](#20-trains-and-buses)
21. [Hiking map, indoor maps and house numbers](#21-hiking-map-indoor-maps-and-house-numbers)

**Making it feel right**

22. [Camera and fingers](#22-camera-and-fingers)
23. [Loading, fading and saving tiles](#23-loading-fading-and-saving-tiles)
24. [Speed, heat and memory](#24-speed-heat-and-memory)
25. [Location dot and pins](#25-location-dot-and-pins)

**The rest of the app**

26. [Search and place cards](#26-search-and-place-cards)
27. [Directions](#27-directions)
28. [Turn-by-turn navigation](#28-turn-by-turn-navigation)
29. [Voice](#29-voice)
30. [Offline maps](#30-offline-maps)
31. [Look Around](#31-look-around)

**Doing it**

32. [A good order to build in](#32-a-good-order-to-build-in)
33. [What to check, and where](#33-what-to-check-and-where)
34. [Where to find it in this code](#34-where-to-find-it-in-this-code)

---

## Use the ready-made engine

You do not have to write a map engine. This repository contains one: it downloads the tiles, reads them, draws them, handles touch, and also does directions and
trip tracking. The rest of this guide explains how it works, for changing it or for writing your own.

It is not a separate package. It is these folders. **Copy all of them and keep them in the same places relative to each other**, because the build file looks for
them there.

| Copy this | What it is |
|---|---|
| `core-app/app/src/main/cpp/` | **The engine**, in C++, with its shaders and its build file `CMakeLists.txt` |
| `core-app/navcam/` | The Rust part: traffic, transit, indoor, offline, trip camera. The build file compiles it by itself |
| `renderer-core/` | Readers for buildings, detailed streets and 3D models |
| `core-app/app/src/main/assets/` | Fonts, icons, road signs, transit signs and certificates, about 23 MB. Leave out `flyover/` if you do not need its sample |

For Android, also these Kotlin files. They connect the engine to the phone. They are in `core-app/app/src/main/kotlin/com/iosmaps/core/`:

| File | What it does |
|---|---|
| `NativeCore.kt` | **The list of all commands.** Keep its package name `com.iosmaps.core`, or the engine cannot be found |
| `MapSurface.kt` | The view that shows the map |
| `MapTextPlatform.kt`, `PlatformGlyphs.kt`, `LabelAppearanceBook.kt`, `SfProTracking.kt`, `SourceLineBreaks.kt` | Text |
| `CoreArtwork.kt`, `CoreShields.kt` | Icons and road signs |
| `FlyoverLoader.kt`, with `com/iosmaps/rea/flyover/` from both the `kotlin` and the `java` folder | Flyover only |

**To build it** you need the Android NDK, CMake, and Rust with the targets `aarch64-linux-android` and `x86_64-linux-android`. The build downloads three libraries by
itself: BoringSSL, curl and a JSON reader. Versions are in `core-app/app/build.gradle.kts` and `CMakeLists.txt`. The full recipe that is used for every release is
`.github/workflows/build.yml`.

**What you tell it.** The commands in C++ are in `core.hpp`:

| Command | Effect |
|---|---|
| `start`, `surface`, `surfaceGone`, `setResumed` | Start, give it a screen, take it away, pause |
| `touch`, `fling`, `flyTo` | Move the map |
| `setSatellite`, `setTraffic`, `setTransit`, `setBuildings3d`, `setIndoor`, `setHiking` | Layers on and off |
| `placeAt`, `incidentAt`, `transitLinesAt` | What is under a tap |
| `project`, `unproject` | From a place to a spot on the screen, and back |
| `setUserLocation`, `setUserHeading` | The location dot |
| `markImage` and the commands after it | Your pins and lines |

**What stays your work:** the screens, search field, place cards, voice, GPS, permissions and notifications. This app's versions of them are in the other Kotlin files
and can be used as an example.

**On something other than Android:** most of the engine does not know what it runs on. These files use Android and need your own version:

| File | Uses Android for |
|---|---|
| `core_jni.cpp` | The connection to Kotlin. Replace it with calls to `core.hpp` |
| `core.cpp`, `core.hpp` | Reading assets, screen settings, phone temperature |
| `vk_renderer.cpp`, `vk_renderer.hpp` | The window to draw in |
| `text_engine.cpp`, `text_engine.hpp` | Shaping text and drawing letters, through the Kotlin text files. **The largest piece of work** |
| `satellite.cpp` | Unpacking JPEG |
| `screen_ticks.cpp` | The rhythm of the display |
| `diag.cpp` | Logs |

- iPhone and Mac need a layer that turns Vulkan into Metal, such as MoltenVK.
- The build file also needs a Rust target for your system.
- In a web page the readers and the rules can be reused, but the drawing part has to be written for WebGPU or WebGL.

## 1. The whole thing in one page

The map is not a picture from a server. Apple sends **shapes and numbers**, and the app draws them on the graphics chip.

```
 1  Version list      Which tile kinds exist, their address and version
        |
 2  Stylesheet        One file with the look of everything, at every zoom
        |
 3  Camera            Where are we looking, how far away, how tilted?
        |
 4  Tile choice       Which squares, of which kinds, does that need?
        |
 5  Download          Signed request, one per square and kind
        |
 6  Unpack            Shapes, heights, names, and a list of attributes for each
        |
 7  Match             Attributes + map mode -> a style in the stylesheet
        |
 8  Build once        Turn shapes into triangles, save them on the phone
        |
 9  Draw              Many layers, in a fixed order, every picture
```

Three ideas carry the whole design:

1. **A place on the map is made of several tiles of different kinds.** Land comes from one, roads from another, lanes from a third, buildings from
   a fourth. You download them separately and stack them.
2. **A tile holds no colours for most things.** It says "this is a road of class 9". The stylesheet says what class 9 looks like at this zoom.
   Detailed streets and buildings also get colours from material files.
3. **Shapes are built once; only the look changes with zoom.** Do not rebuild a tile because the zoom changed. Keep the shapes and change widths
   and colours.

## 2. What you have to bring yourself

Apple's servers supply the map data. These parts are yours:

| You need | Why | What this app uses |
|---|---|---|
| A drawing engine | Reads the tiles and draws them | **The engine in this repository.** See [Use the ready-made engine](#use-the-ready-made-engine). To write your own: Vulkan, Metal, WebGPU or OpenGL all work |
| **A navigation voice** | Apple sends the sentences as **text only**. There is no audio | Any text-to-speech. See [Voice](#29-voice) |
| Position and compass | GPS, speed, direction of travel, compass direction | Android's location service |
| Fonts | The look depends on Apple's San Francisco font with its width and size settings | A font file you have the right to use. Another font works but needs its own spacing |
| Icons, road signs, transit signs | The tiles only hold numbers for them | Apple's icon packs, turned into picture sheets. Listed in the version list as resources |
| Text layout | Accents, Arabic, Chinese, right-to-left text | The phone's own text shaping, then letters drawn by the engine |
| Encryption functions | Tile requests are signed | SHA-256, SHA-512, HMAC and AES-256-CBC from any normal library |
| Picture decoders | Photos and textures come in several formats | JPEG, PNG, HEIC/HEVC (Flyover, Look Around) and ASTC textures |
| Background running | A trip must go on with the screen off | On Android a foreground service of the type "location" with a notification |
| Weather | Not in the map data | Open-Meteo |
| Height profile for walking and cycling | Drawn in the route card | OpenTopoData. **You do not need it:** Apple sends a profile with the route. See [Directions](#27-directions) |
| Public transport routes, planned departures, stops chosen in the route planner | Part of the route planner | Google Routes API, with a key of your own. **You do not need it:** Apple answers all three. See [Directions](#27-directions) |

**You do not need your own map server.** The phone talks to Apple directly.

**Check the terms first.** Apple does not document these servers for other apps and can change them at any time. Whether your use is allowed is
for you to find out before you publish. Fonts, icons and place photos have owners too.

**If you start from this code instead of from zero**, change these first:

| Change | Where |
|---|---|
| App id and name | `core-app/app/build.gradle.kts` and the manifest |
| Address for app updates | `Updater.kt` (it points to this repository) |
| Address for the map update file | `FlyoverRules.kt` |
| Address of your own server, for logs and the cloud voice. Leave it out and the app sends no logs and uses the phone's own voice | Environment variable `NATIVE_TEST_DIAGNOSTIC_URL` while building |
| Token of the cloud voice | Environment variable `NAV_TTS_TOKEN` while building |

## 3. Where each piece of data comes from

| Data | Server | Form |
|---|---|---|
| Version list | `gspe35-ssl.ls.apple.com/geo_manifest/dynamic/config` | Protobuf |
| Stylesheets, icons, textures | `gspe21-ssl.ls.apple.com` | Plain download, no signing |
| Vector tiles: land, roads, streets, buildings, places, transit | `gspe19-ssl.ls.apple.com/tile.vf` | VMP4, signed with **headers** |
| 3D models and materials | `gspe19-ssl.ls.apple.com/asset/v3/...` | DVas and DvMt, signed in the **address** |
| Satellite photos, city lights, mountain heights, Flyover | `gspe11-ssl.ls.apple.com/tile` | JPEG and others, signed in the **address** |
| Live traffic | `gspe12-ssl.ls.apple.com/traffic` | Own bit format, signed with headers |
| Search, place cards, departures, live trains, address lookup | `gsp-ssl.ls.apple.com/dispatcher.arpc` | Protobuf in a small envelope, no key |
| Directions, trip updates, traffic alerts | `gsp-ssl.ls.apple.com/directions.arpc` | Same envelope, no key |
| Offline areas | `gspe121-ssl.ls.apple.com/api/...` | Protobuf, then archives, no key |
| Look Around | `gspe76-ssl` (where) and `gspe72-ssl` (pictures) | Protobuf and HEIC |

Take tile addresses from the version list, not from this table. They can change.

## 4. The layers

Each row is one tile kind. "Zooms" are the levels Apple really has data for. Above the last one you keep drawing the last one, larger.

### The normal map

| Kind | What is in it | Zooms | When it is used |
|---|---|---|---|
| **1** | Land, water, parks, borders between areas, town and area names | 1-8, 10, 12, 14 | Always |
| **20** | Flat road lines, road names, road signs, country and state borders, railways | 1-15 | Normal map and globe |
| **66** | The same roads **with heights**, plus the Equator and tropic lines | 1-15 | Instead of 20, where detailed streets are shown |
| **58** | Detailed streets: road surfaces, sidewalks, lanes, crosswalks, painted arrows, trees, ground height. On the globe: land and sea colours | 1-17 | Detailed cities close up, and the globe |
| **61** | A yes/no map of where the detailed city look is allowed | 7 only | Decides between 20 and 66 + 58 |
| **73** | Buildings with real heights, and where landmarks stand | 12-15 | Flat outlines and 3D |
| **68** | Shops, restaurants, stations and other places | up to 17 | Always |
| **59** | 3D models: landmarks and trees, fetched by id | by id | 3D |
| **60** | Materials: colours and patterns, fetched by id | by id | Streets, buildings, globe, models |
| **79** | The ground at the North and South Pole | level 3 cells | Globe |

### Extra layers

| Kind | What is in it | Zooms | When it is used |
|---|---|---|---|
| **22** | Which road has which traffic number | 7-15 | Traffic |
| **12** | Speeds now, accidents, roadwork, closures | **8 and 12 only** | Traffic |
| **37** | Train, subway, tram and bus lines, stations, badges | 10, 13, 14, 15 | Transit |
| **30** | Floor plans of airports, malls and stations | 10 and 15 | Indoor |
| **90** | Height lines, in feet and in metres | 13 and 15 | Hiking |
| **83** | Shaded hills, as a picture | 1-15 | Hiking |
| **88** | Which places count as hiking areas | 12 | Hiking |

### Satellite

| Kind | What is in it | Zooms |
|---|---|---|
| **7** | Photos from above, 512 x 512 | 1-22 |
| **33** | City lights at night. Only the red part of the picture is used | 1-7 |
| **91** | Photos of the poles | 1-4 |
| **92** | Height of the ground, for mountains | 7, 11, and 13 in some regions |
| **98** | Flyover: photo-real 3D city | 13-20 |
| **100** | Which height layers of Flyover exist where | use 13 |

### Rules for choosing layers

- **Use 20 or 66 for the roads of one square, never both.** Both hold the same streets.
- **Kind 61 makes that choice, not the presence of a tile.** Countryside also has kind 58 and 66 tiles, but with hardly anything in them. If you
  switch because a tile exists, streets and bridges disappear there.
- While the kind 61 tile is still loading, treat the area as normal.
- **Take places from 68, not from 13.** Kind 13 also holds places, but without the popularity numbers that the stylesheet asks for, so its places
  match no style.
- **Lanes and crosswalks start in the kind 58 tile of zoom 15.** The zoom 14 tile has the surfaces but none of the markings.
- Road lines in kind 1 tiles are replaced by those of 20 or 66.
- **From style zoom 16 the stylesheet hides the main road lines of kind 66.** The street surfaces of kind 58 are the road from there on. Below 16 it is the
  other way round: the road surface is hidden, but bridge decks and sidewalks are not, so draw those **under** the road lines.
- Stations are in kind 37, not in 68.
- Traffic tiles need the road tile of the same square. They hold no shapes of their own.

## 5. What is drawn on top of what

From the bottom up, for the normal map:

| # | Layer | From |
|---|---|---|
| 1 | Background colour | Stylesheet |
| 2 | Bare ground of detailed streets | 58 |
| 3 | Land, water, parks | 1 |
| 4 | On the globe only: land and sea colours, poles | 58, 79 |
| 5 | Detailed grass and land cover | 58 |
| 6 | Height lines, then the soft edge of trails | 90, 20/66 |
| 7 | Flat building shapes, and landmarks seen from above | 73, 59 |
| 8 | Road edges ("casing") | 20 or 66 |
| 9 | Road fill | 20 or 66 |
| 10 | Road surfaces and sidewalks | 58 |
| 11 | Lane lines, then railway tracks with ties close up | 58, 66 |
| 12 | Crosswalks, painted arrows and words | 58 |
| 13 | Traffic, or train and bus lines | 12 + 22, 37 |
| 14 | Indoor floor plan | 30 |
| 15 | Standing buildings, landmarks, trees | 73, 59, 58 |
| 16 | Names, icons, signs | 1, 20/66, 68, 37 |
| 17 | Location dot, route line, pins | Your app |

Rules that go with the table:

- **Draw all road edges before all road fills**, across every tile on screen. Otherwise a border line cuts through each crossing.
- **Sort by the order number in the stylesheet (property 104)** inside each road step, across all tiles together and not tile by tile.
- **The painted lanes are an exception.** The stylesheet's order would put bus and bike lanes under the road. Use the order from their materials.
- **Overlapping bridges are sorted by real height, not by drawing order.** Use a depth test on the street surfaces, on the flat map too. See
  [Detailed streets](#13-detailed-streets).
- In satellite mode, photos replace steps 1 to 12. In Flyover the 3D city replaces the photos.
- The route line and car are drawn above the names, but they must be tested against buildings, so that a building in front dims them.

## 6. The version list

This is the first thing to load. Without it no tile can be requested.

- Ask as an iPhone: the address carries the app name `geod`, the phone model, the system version and the country. The full address is
  `MANIFEST_URL` in `core.cpp`.
- The answer is a protobuf message of about 335 KB.

| Field | Meaning |
|---|---|
| 30 | A token, needed for signing |
| 2, repeated | One record per tile kind |
| 72, repeated | Files such as stylesheets and icon packs: type, name, SHA-1, scale |
| 92 | Base address for those files |

Inside a tile kind record: 1 = address, 3 = kind, 5 = version (id, and the zooms and areas it covers), 6 = scale, 7 = size, 16 = request style.

- The same kind can be in the list several times. Take the first record with the right scale and size:

| Kinds | Scale | Size |
|---|---|---|
| Most vector kinds | 0 | 2 |
| 7 and 33 | 1 | 2 |
| 92 | 1 | 1 |
| 91 | 0 | 2 |

- For kind 1, field 16 must also be 1.
- Size 0, 1, 2 means 128, 256, 512.
- **Read the list of covered zooms and use it.** If a square is not covered, go to its parent, then the parent of that, until one is. That is how
  a view at zoom 13 correctly ends up with the zoom 12 tile of kind 1.

**Keeping up with new map data**

- Apple does not push updates. When a version is retired, its tiles answer **HTTP 410**. Load the version list again at once and repeat the request.
- Otherwise load it again every 12 hours. Send the ETag from last time; the answer is then empty if nothing changed.
- If loading the new list fails, keep using the map you have.
- When a version is replaced, delete its saved tiles.

## 7. Asking for a tile

There are two ways of signing. Using the wrong one gives an error that looks like a missing tile.

### Way A: headers

For vector tiles and traffic (all kinds on `gspe19/tile.vf` and `gspe12`).

```
GET  <address from the version list, WITHOUT its ?query>

Maps-Tile-X:      4823
Maps-Tile-Y:      6158
Maps-Tile-Z:      14
Maps-Tile-Style:  <the removed query>&style=1&size=2&scale=0&v=<version>
Maps-Auth-Token:  <signature>
```

- Signature = Base64( HMAC-SHA256( key, version number as text ) ), where key = SHA-512( fixed text + token from the version list ). The exact
  steps are in `tileAuth()` in `apple_tiles.cpp`.
- One signature works for every tile of that kind until the version changes.
- **Move the query out of the address.** With `?flags=...` left in it, some of Apple's delivery servers answer 403 and others 200.
- For the poles (kind 79) add `&f=2` (north) or `&f=5` (south) to the style header.

### Way B: in the address

For satellite photos, city lights, mountain heights, Flyover, models and materials.

- The address gets an `accessKey` at the end: an expiry time (now + 4200 seconds), 16 random characters and an AES-256-CBC encrypted copy of the
  path. The exact steps are in `signedPhotoRequest()` and `signedAssetRequest()` in `apple_tiles.cpp`.
- Models and materials need a session number `sid` of 40 random digits as well. Photos do not.
- Make the key fresh for each request.

| What | Address form |
|---|---|
| Satellite | `?style=7&size=2&scale=1&v=..&z=..&x=..&y=..` |
| City lights | the same with `style=33` |
| Poles | `?style=91&size=2&scale=0&v=..&z=..&x=..&y=..&f=2` or `5` |
| Mountain heights | `?style=92&size=1&scale=1&v=..&z=..&x=..&y=..` |
| Flyover | `?style=98&v=..&region=0&z=..&x=..&y=..&h=..` with **no** size or scale |
| Model or material | `/<id>/<version>?style=59&preflight=2` or `style=60` |

### Rules for both

- **All vector tiles have the same address.** Only the headers differ. Any cache, download queue or "already loading" check must use kind + version
  \+ z + x + y as its key. A key made from the address alone puts the wrong place on the screen. This also applies to the HTTP cache of your
  network library.
- x and y are the usual web map numbers, with y counted from the north.
- An empty place is not an error. It can be a 30-byte VMP4 file, a 4-byte photo (then draw the photo of the parent square), or a normal 200 answer
  with no body (Flyover, heights). Remember it as "nothing here", and do not ask again in every picture.
- Some answers are gzip-packed without saying so. Check for the bytes `1F 8B` first.
- Six downloads at a time per server is a good number over HTTP/1.1.
- If one kind is refused, pause only that kind. The others go on.
- A saved file must be found again under the same layer it was saved for. If the check on reading does not match what was written, every file is
  thrown away and downloaded again without any visible error.
- When two parts of the app want the same file, let one download it and the other wait. Give the wait a limit.

## 8. Zoom numbers

The word "zoom" stands for five different numbers. Mixing them up gives a map that is almost right: names too early, roads too thick, wrong tiles.

Let **Z** be the zoom of the camera, where the whole world is 256 x 2^Z points wide.

| Number | How to get it | Used for |
|---|---|---|
| Camera zoom | Z | Moving the map |
| Style zoom | Z - 1 | Every value from the stylesheet and the materials |
| Label zoom | Z - 1, rounded down for looks | When names appear and how large they are |
| Tile level | round up (Z - 0.99), then **minus 1** | Which tile to download |
| Screen-independent zoom | Z - log2(screen width in points / 256) | Globe or flat, tilt limit, 3D rules |
| Zoom in `maps://` links | Z + 1 | Opening and making links, and comparing with an iPhone |

- "Minus 1" for the tile level: Apple picks squares of 256 points, but its tiles are 512, so the tile is the parent of the picked square.
- Colours and widths are given for whole zooms. **Blend them for the zoom in between**, or roads jump in width while you pinch.
- On a tilted map, one level for the whole screen is wasteful. Pick squares one by one: keep a square when it covers at most
  2^1.98 x 256 x 256 points on the screen, otherwise split it in four. Far squares then stay coarse by themselves.

## 9. The tile format

Vector tiles are "VMP4" files.

```
"VMP4"   4 bytes
version  u16
count    u16                          number of chapters
then per chapter:  u16 tag, u32 offset, u32 length        (10 bytes, little-endian)

each chapter:  first byte 0 = plain
               first byte 1 = u32 unpacked size, then zlib data
```

### Chapters worth knowing

| Tag | Content | In kinds |
|---|---|---|
| 10 | Texts (names, road numbers) | most |
| 20 | Points of all shapes, and heights of roads | most |
| 30 | Single points: places, towns | 1, 68, 30 |
| 31 | Lines: roads, borders, rails | 1, 20, 66 |
| 32 | Areas: land, water, parks, rooms | 1, 30 |
| 100 | Detailed street surfaces, lane lines, painted signs, trees | 58 |
| 101 | Ground height as a 64 x 64 grey picture, 16 bit | 58 |
| 103 | Yes/no map of detailed cities | 61 |
| 128, 129 | Transit systems and lines; track pieces and stations | 37 |
| 137 | Places, buildings and floors | 30 |
| 142 | Buildings | 73 |
| 147 | Where landmarks stand | 73 |
| 154, 155 | Climate; ground material picture | 58 |
| 158 | Shaded hills | 83 |
| 161, 164 | Height lines in feet; in metres | 90 |
| 168, 169 | Hiking areas and their outlines | 88 |
| 170 | Mountain heights | 92 |

### Points (tag 20)

- Bits are read from the highest to the lowest.
- Each shape has a full first point and then differences to the point before.
- A coordinate becomes a number from 0 to 1 by dividing by (2^bits - 1).
- **Inside a tile, y goes up (north). Tile numbers go down (south).** Turn it around once, in one place.
- Some tiles hold curves instead of straight pieces. A flag in the header says so. Flatten them with a tolerance of 1/1024 of the tile, or 1/4096
  above zoom 14.
- Keep a list of which original point became which flattened point. Traffic counts the original ones.
- After the points can come heights: one per point, in metres. Kind 66 has them. Kind 20 does not.

### Attributes

- Every line, area or point has a list of number pairs, for example `1 = 9` (road class: freeway).
- **The list runs on from one feature to the next.** A feature only says what changed: added, changed or removed. Read them in order and carry the
  list along. Lines start with `5 = 1`, areas with `5 = 2`.
- One area can have several rings. Rings inside others are holes.

Attributes you will meet often:

| Number | Meaning |
|---|---|
| 1 | Road class. 9 and 10 freeway, 7 and 8 highway, 5 larger street, 4 street, 23 service road, 1 footpath |
| 4 | Country |
| 5 | Sort of feature |
| 6 | Sort of place. 8 coffee, 11 hotel, 18 park, 112 fuel, 188 subway, 314 pizza |
| 10 | Importance |
| 12 | Railway |
| 82, 89 | Class and popularity of a place |
| 85 | First zoom at which the name may show |
| 100, 101 | Sort of street surface; colour of the paint |
| 185 | 2 = trail |

### Formats that are not VMP4

| Data | Format |
|---|---|
| Buildings (inside 142) and tree positions | Point cloud packing like MPEG G-PCC, with Apple's own header |
| Street meshes, models | Apple's own mesh packing. Readers: `tmesh.cpp`, `dv3d.cpp`, `dvas.cpp` |
| Live traffic (12, 22) | Bits from 32-bit words, **lowest bit first**, the opposite of VMP4 |
| Flyover (98) | "R3D": packed mesh, small triangles for plants, and three HEIC pictures |
| Offline pieces | cpio archives, with LZFSE inside for some entries |

Treat every file as possibly broken. Check lengths before reading and set a limit on sizes, so a bad tile leaves a gap and not a crash.

## 10. The stylesheet

- It is the resource of type 0 named `default-<number>.styl` in the version list, about 500 KB. Load it from `<base address>stylesheet/<name>`.
  It needs no signing. Check it against the SHA-1 in the version list.
- There are others: `scene-...styl` holds light, sky and the navigation cameras.

### From feature to look

```
attributes of the feature
  + attributes of the app (map mode, light or dark, ...)
        -> walk the matching tree
        -> one style
        -> values for this zoom
```

- A style can inherit from other styles, have different values per zoom range and have extra values under conditions. Apply them in that order.
- If the tree has a branch for "has this value" and one for "not set", try both. The style with the higher score wins.
- If nothing matches, nothing is drawn. Some features are meant to stay invisible.
- **A missing "visible" value (property 91) means visible.** The same goes for the other yes/no values of names.
- Values have different sizes. Some are 4-byte numbers with a fraction, some are a single byte. The strength of the hill shading (194) is one byte; read
  as a 4-byte number it gives nothing.
- **Matching is the slow part.** Do it once when the tile is built. Many features share the same attributes, so remember results.

### Attributes your app must add

These describe the state of the map. **Without them most features match nothing or get a wrong look.**

| Number | Meaning | Values |
|---|---|---|
| 65536 | Map mode | 0 browsing, 3 navigation |
| 65537 | Light or dark | 0 light, 1 dark |
| 65605 | Emphasis | 0 muted, 1 driving, 2 explore |
| 65617 | Ground mode | 0 normal map, **1 detailed city** |
| 65549 | Transit map | 2 in transit |
| 65550 | Selection or building state | 0; 4 while a transit line is selected |
| 65538 | This line is selected | 1 |
| 65659, 65660 | Hiking shown; 3 = map without height lines, 4 = with them | 1; 3 or 4 |

- Normal browsing: `65536=0, 65537=0, 65605=2, 65617=0`.
- In detailed cities use `65617=1` for the roads of kind 66, their names and the parks. Roads turn grey-blue, names turn white with a dark edge and
  grass gets a deeper green. This is one switch for the whole look: do not mix the two on the same street.
- When a place is open, set 65605 to 0 for town names. They turn grey, and the chosen place stands out.
- For names three more must be set, all to 0 unless the feature has its own value: `65612`, `65594`, `65542`. Without 65542, continents and oceans match another style and lose their wide spacing.
- "Not set" and "set to 0" are different answers for the matching tree.

### Properties you will need

| Number | Meaning |
|---|---|
| 91 | Visible at this zoom |
| 92 | Fill colour |
| 93 | Edge colour |
| 94 | Width in points |
| 97 | Edge width **on each side**. Full width = 94 + 2 x 97 |
| 104 | Drawing order |
| 300, 301 | Dash pattern of fill and edge, in **quarter points** |
| 9 | Text size |
| 111, 117 | Capitals; small capitals |
| 115, 116 | Text colour; text edge colour |
| 109 | Width of the text edge |
| 119 | Letter spacing |
| 120, 121, 128 | First zoom of a road's name; first zoom of its signs; signs allowed |
| 157 | Rank of a name. **Lower wins** |
| 193, 370 | Free space around a name; the same up and down |
| 226 | Distance between repeated names |

- **Colour bytes are stored as alpha, blue, green, red.** Read the other way round, reds and blues swap. On grey roads that is easy to overlook.
- Many colours are see-through on purpose. Keep the alpha.

## 11. Materials

Detailed streets, buildings, the globe and 3D models get colours from materials (kind 60, "DvMt" files), not from the stylesheet.

- A mesh names a material by a 64-bit number. Fetch the file once and save it for good.
- A file holds several variants. Choose with the same map state, numbered without the 65536: `0` map mode, `1` light or dark, `69` emphasis,
  `81` ground mode.

| State | Values |
|---|---|
| Browsing | 0 = 0, 69 = 2, 81 = 1 |
| Navigation | 0 = 3, 69 = 1 |

| Key | Meaning |
|---|---|
| 27 | Colour |
| 26 | Alpha |
| 11 | 0 = hidden |
| 9 | Order |
| 10 | Line width in metres. 0.2 if missing |
| 21, 22 | How a building's own colour is toned |
| 30 | Colours by water depth |
| 31-34 | Changes for hot, cold, wet and dry places |

- **The stylesheet has spare colours for these things. Do not use them.** Bus lanes and bike lanes share one yellow there. The materials make bus
  lanes pink (`#f1b6b4`) and bike lanes green (`#51a495`).
- Values differ per zoom. Blend them like the stylesheet's.
- **Mix colours in linear light:** turn sRGB into linear, blend, light, turn back once at the end. Mixing the plain numbers gives colours that are
  close but visibly off, most of all with see-through paint.

## 12. Land, water and roads

**Areas**

- Fill with property 92, sorted by property 104. Cut them into triangles; follow the non-zero rule so holes stay open.
- On the globe, cut large areas into a grid first. Otherwise long triangles cut straight through the curved Earth.
- Features cross tile edges. Clip each tile to its own square.

**Roads**

- A road is a centre line. Turn it into a strip: two corner points per point of the line, and the width added on the graphics chip. Then a zoom
  change needs no new shapes.
- Widths are in points, so a road does not grow with the map. It grows because the stylesheet has a larger width for the next zoom.
- See-through roads must be painted once per pixel. Overlapping pieces would otherwise get darker at each crossing.

**Other lines**

- State and country borders have uneven dashes over a pale band.
- Railways are lines with attribute 12. From style zoom 16 they are drawn as two strips, where the dashes of the middle strip make the ties.
- One-way streets have small arrows from attributes in the road tile. Leave them out where arrows are already painted on the road.
- Trails are a thin white line with a soft dark edge. Without the edge they are nearly invisible.

## 13. Detailed streets

Kind 58, chapter 100. This is what makes lanes and crosswalks.

**What is in it**

| Part | How to draw it |
|---|---|
| Surfaces: road, sidewalk, block, median, driveway | Triangles with a material |
| Lane lines | Center lines with a material. Width in **metres** (key 10) |
| Crosswalks and hatched areas | Triangles with a direction for the stripes |
| Arrows and words: STOP, ONLY, BUS, bikes | A centre, a size, a turn and a material picture. From style zoom 18 |
| Trees | Positions and model numbers |

**Rules**

- Dashes of a lane line come from the material picture: repeat length = line width x picture height / picture width. Count the distance from the
  start of the line and keep counting across its gaps, or the dashes start again at each piece.
- Painted lanes are hidden below style zoom 17, half see-through until 18, then 0.85 until 20.
- The large terrain sheet that covers the whole tile belongs at the very bottom. Drawn later, it hides the parks.
- Surfaces come in two groups. Sorts 3, 10, 20, 21 and 23 (attribute 100) are ground and go below all roads. All others are street and go above. Sort by order number
  only inside a group. One sort over everything paints grass over roads inside parks.
- Some surfaces match no style but do have a material: ponds, sports courts, sand. Draw them by their material. Do not drop them.
- Water in this layer has its own height. Draw a pond at that height, not at zero.
- Fade crosswalks and stripes out when they get smaller than a few pixels. They flicker otherwise.
- During a fade, put all heights of the new tile into the depth first and then the colours. Otherwise the ground below shines through every street for a
  moment, which looks like a flash.

**Bridges and crossings**

- Every surface has real heights. **Keep the depth test on for these surfaces, even when the map is flat and seen from above.** That is what puts
  the right ramp on top at an interchange.
- Bridge pillars are in the building tiles, as round buildings that end just below the deck. With the depth test they are hidden under the road.
  Without it, dots appear on the highway.
- Two versions of the same street, for example during a fade, lie a few centimetres apart. Do not test them against each other, or splinters
  flash up. Give each version its own round of depth.

## 14. Buildings, landmarks and trees

**Buildings (kind 73, chapter 142)**

- Each building has one or more parts. Each part has outline rings, a base, a roof height, a colour of its own and a material.
- Height in metres = raw number x (zMax - zMin) / 2^(zBits - 1). There is no correction for latitude.
- **Measure walls from the base of each part, not from zero and not from the street.** A tower on a podium starts at the podium's roof.
- A base of exactly 0 is valid. Low-lying cities have it.
- A tile flag says how to read the base. If it is set, each part has its own base number. If not, the base is the **highest** ground point of its outline.
- **Buildings on a tile edge are in both tiles, complete.** Draw them once, or see-through ones get darker and solid ones flicker.
- Tiles exist only up to zoom 15. Closer up, one view needs just a few of them.

**Building colours**

- The building's own colour is not the final one. The material sets the range of brightness (key 22) and how much of the tint stays (key 21), then
  multiplies with its own colour and the light.
- `0,0,1` means "no colour of its own": draw it white.
- In detailed cities the iPhone draws no outline around buildings. Elsewhere the stylesheet has one.
- During navigation buildings are white and 80 % solid, so the street behind shows through. **Draw all of them into the depth first, then in
  colour.** Only the nearest wall is blended, and you never see one building through another.

**Landmarks**

- Positions are in kind 73, chapter 147. The models are kind 59, the textures are inside the materials as ASTC 8x8 pictures. The second picture is
  a glow layer; the day map does not need it.
- **A landmark is in real metres, and its scale is for the Equator.** On a flat map, divide by cos(latitude), or it is too small everywhere else:
  a quarter too small in New York.
- Some models have their zero point in the middle and not at the bottom. A bridge then reaches below its position. That is right.
- Models and other passes with their own picture change what is bound on the graphics chip. Bind the map's own data again afterwards. If you forget it, all streets
  vanish on a turned map as soon as a landmark is in view. Some graphics drivers hide the mistake, others do not.
- The building tile has no block where a landmark stands. On the flat map draw the model from above, or there is an empty plot.

**Trees**

- Positions are in kind 58, chapter 100, packed as a point cloud. There is only a handful of models. They are one unit high, and each position has a size.
- **Trees use the size of the tile in local metres, with cos(latitude).** That is different from landmarks.
- Draw many copies of one model in one go. Use simpler models further away.
- A tree model has ten colour sets, and the first four are empty. Use the one that the tile names, not the first in the file.
- The point cloud packing is close to MPEG's, but the public MPEG reader does not read it: Apple's header is different, and one flag decides whether the origin
  is in the file at all.
- Trees use their own height. Do not place them on the ground yourself.

**When they stand up**

- Buildings stand only when 3D is on and the map is tilted. Turning the map alone keeps them flat.
- Going back to flat: tilt the map down first, then remove the buildings.

## 15. Height

Everything in 3D must agree on what height zero is.

- Heights of roads, streets, buildings and routes are metres from the **same zero**. Do not add a correction for sea level to route heights. It
  puts the line tens of metres off.
- Satellite heights (kind 92) and Flyover are metres above the WGS84 ellipsoid. That is a **different** zero. Do not mix them with the street map.
- On the flat map height is only used to decide what is on top. In 3D it also moves things up.

| Thing | Take its height from |
|---|---|
| Street surfaces | Their own points, chapter 100 |
| Road lines and names along roads | Kind 66 |
| Place names, pins, location dot | The ground picture, chapter 101, blended between four samples |
| Buildings | Their own base |
| Trees and landmarks | Their own position |
| Route line and car | The route's own heights, from the directions answer |
| Touches | The raised ground under the finger, not height zero |

- The ground picture knows no bridges. **Never use it for the route**, or the line drops through every overpass.
- Ground picture: metres = lowest + sample x step, where step = (highest - lowest) / 2^(bits - 1). The header holds all three
  numbers. The first row is north.
- A line that lies exactly on the ground loses about half its pixels in the depth test. Lift it a little for the test only.
- When the 3D ground is raised, tile choice must know it. High ground reaches into the picture from squares that look off-screen.

**Light in 3D**

- The sun stands in the west (270 degrees), 70 degrees high, plus soft light from the sky. Level ground gets a factor of about 1.02, sides that
  face away 0.5 to 0.6.
- On the flat map the factor is 1. Blend between the two while tilting.

## 16. Names, icons and road signs

Names take the most work after the roads.

**Which names show**

1. Collect all names on screen whose zoom range fits: property 91, and attribute 85 of the feature.
2. Sort by rank (property 157, lower first).
3. Place them one by one. If the spot is taken, try the next spot allowed. If none is free, leave the name out.

- There is no fixed number of names per zoom. The number is what survives this.
- Allowed spots around an icon are in the stylesheet: below, left, right, above, corners.
- The free space of both names counts (property 193).
- The same name can be in several tiles. Show it once.

**Names along streets**

- One street comes in many short pieces. Join pieces with the same name end to end before placing text. Without that hardly any name fits.
- Follow the curve letter by letter. Leave the name out if the bend is too sharp.
- Turn the text so it is never upside down. Switch with a little delay, or it flips back and forth.
- When a name is laid out again, keep the **middle of the text** on its spot. Keeping the middle letter moves the name by half a letter every time, and it
  creeps along the street.
- Keep finished names of the neighbouring zoom steps. Zooming otherwise prepares the same words again and again.
- **Fix a name to a spot on the ground** and not to the start of the street. Then it stays put while the map zooms and turns.
- Repeat long street names about every 300 points.
- On raised roads (kind 66) ignore property 91 for the street name. It is switched off there, but the name should show.

**When to work them out**

- About ten times a second is enough, on another thread. In between, names move with the map.
- New tiles are the exception: place their names at once.
- Fade in 0.4 seconds, fade out 0.4 seconds.

**Letters**

- Draw letters from a distance-field sheet, so one picture serves many sizes.
- San Francisco has settings for weight, width and size. House numbers use width 60. Small text needs wider letter spacing, which comes from a table
  in the font.
- Street and area names are in full capitals with spacing. Water names are in italics.
- The colour of a place name comes from its icon, darkened.
- Under names lies one soft blurred box per line, not a blurred copy of the letters.

**Icons and signs**

- The sort of place (attribute 6) is the number of the icon.
- Signs come from their own packs: about 890 road sign forms, and 3,518 transit systems. The sign is a background picture plus your text on it, in
  that sign's font.
- Signs belong to the name of the road. They need the zoom of the name **and** the zoom of the sign. Ask the stylesheet for signs with ground mode 1,
  or small county roads fill the map with them.
- Roads that share a highway show their signs side by side in one row.
- Towns have a dot and the largest cities a ring when zoomed out. The stylesheet names the picture (property 113).

## 17. The globe

- Up to a screen-independent zoom of 13 the map is drawn on a round Earth. Above that it is flat unless tilted or turned.
- Use the real shape of the Earth (WGS84), not a ball. The street view and the globe otherwise do not meet.
- Send positions to the graphics chip **relative to the camera**. 32-bit numbers are too coarse for the whole Earth in metres.
- Kind 1 and 20 tiles are bent onto the globe. Large squares need exact positions per point: one bent patch per square is up to 29 pixels off at the
  lowest levels.
- **Hide names and pins on the far side.**
- Test "far side" against an Earth that is a little smaller. Places in deep valleys lie below the ideal shape and would disappear.
- Work out line widths and dashes from the scale at the camera, not from the middle of each tile. Dashes otherwise change length from tile to tile.
- The flat map and the globe use different ways to tell what is on screen. A test with flat, north-up rectangles throws away visible corners on a turned map.
- Keep the distance to the Earth fixed while dragging. In the flat map's projection the scale changes with latitude, so the globe would grow as you
  drag towards a pole.
- Web tiles end at 85 degrees north and south. The caps come from kind 79 (map) or 91 (photos), as pieces of a cube: face 2 is north, face 5 south.

**Land and sea colours**

- They come from kind 58 at low zooms: a material picture (chapter 155), climate (chapter 154) and materials.
- Deserts, ice and forests are the same material with changes for heat and rain.
- The sea is coloured by its depth, which is stored per corner point.
- Everything is computed in linear light, then lit.

**Sky**

- Around the globe is a thin light-blue ring, and behind it 10,000 stars.
- The stars stand around the **camera**, not around the Earth. Turn them with the camera, but do not move them.
- **The normal map has no night side.** Its light follows the camera. Only satellite has real night.

**Limits**

- No turning below a screen-independent zoom of 6. Turn back to north when zooming out past it.
- Largest tilt by screen-independent zoom:

| Zoom | below 3 | 3-14 | 15 | 16-17 | 18 and up |
|---|---|---|---|---|---|
| Degrees | 0 | 35 | 60 | 70 | 75 |

## 18. Satellite and Flyover

**Photos**

- Kind 7, JPEG. A 4-byte answer means "use the parent".
- While a photo loads, show the parent's part, enlarged.
- When switching to satellite, clear the old map shapes. Otherwise they stay visible over the photos.

**Night**

- Comes in between 7,000 and 8,500 km above the ground, from the real position of the sun at this moment.
- City lights are kind 33. Use only red, add it in linear light with a warm tint.

**Mountains**

- Kind 92 gives heights. Raise the photo on a grid. Neighbouring tiles share their edge row, but add a skirt downwards at the edges to hide gaps
  between different levels.
- Flat areas come as PNG, hilly ones in a packed form. Support both, or the mountains are the part that is missing.
- **App's choice:** the ground rises while the map tilts from 0 to 10 degrees, and the height at the middle of the screen counts as zero.

**Haze**

- Far ground fades into light blue. The formula depends on the height of the camera; see `sat.vert`.

**Flyover (kind 98)**

- Shows in satellite, in 3D, when tilted.
- **One square can have many height layers**, the `h` in the address. Tall buildings go on in higher layers. Read kind 100 to know which ones exist:
  asking for all of them wastes about half the requests. At zoom 13 to 16 only `h=0` exists. From 17 on, `h` grows with the zoom.
- Each layer holds a mesh with a photo texture and, separately, plants as small see-through triangles.
- The file holds three HEIC pictures. The first is the colour. Decode it with the phone's **video decoder** (HEVC). The normal picture decoder is far
  slower and becomes the bottleneck.
- The colour is video colour (BT.601). Convert it, or it looks washed out.
- Plants: strength and sharpness are numbers in each tile. Do not use fixed values. Draw them sorted, after the solid mesh.
- Positions are Earth-centred metres. Convert them exactly, or neighbouring tiles miss each other by metres.
- The start of the file changes a little between versions of the data. Look for its parts by their marks, not at fixed places. Older versions stay available
  for a while: remember the last version that could be read and fall back to it.
- An empty height layer below one that has data is suspicious. Ask again later.
- Pick squares by size on screen and load the nearest first. Keep the coarse square until all finer ones are there.
- This is the heaviest layer. Set a limit on graphics memory (this app: 400 MB) and drop what was not seen for longest.
- If Flyover is a view of its own over the map, make sure it is really see-through where it has no data.

## 19. Traffic

Three tiles together make one traffic line:

```
road tile (20 or 66)     the shape of the road
skeleton tile (22)       road line number 57, section 2  =  traffic road 881234
live tile (12)           traffic road 881234, from here to there, speed class 1
```

- Roads are found **by counting**: the n-th line of the road tile with the same z, x and y. So the skeleton and the road tile must be of the same
  square and come from the same version list. Count original points, before curves are flattened.
- Live tiles exist only at zoom 8 and 12. Use the one above your square.
- Where raised roads are shown, count in the kind 66 tile instead of 20, so the traffic lies on the bridge.
- The width of the road numbers in the file is rounded **up**: log2 of the count, upwards. Rounding down reads most tiles and breaks on some.
- Load the live tile again every 120 seconds. Shapes stay, colours change. Never save it.
- Speeds, light map: 0 `#720a23`, 1 `#e00e27`, 2 `#f7be14`, 3 `#31c456`. Class 4 = draw nothing.
- **The iPhone does not show green.** Its setting for it is off.
- The two directions lie next to each other when zoomed out and move onto the middle of the road close up. Which side is which depends on the
  country: the skeleton tile says left or right.
- Accidents, roadwork and closures are in the same live tile, after the speeds. Show them from zoom 11.
- Their position is a whole number: value x 360 / 2^32, minus 90 for the latitude. Each has three texts: street, details, cross street.

## 20. Trains and buses

**Lines**

- Chapter 128 lists systems and their lines with colours. Chapter 129 lists pieces of track, each with the lines that use it.
- Lines on the same track are drawn side by side. Work out a slot for each line from its width and the gap, and centre the bundle on the track.
- Lines of the same colour and system on one track are merged into one.
- At a junction a line slides from one slot to another over 25 **metres** on the ground, not screen points. Without that, lines jump.
- White edge first for all, then the colours.

**Look**

- Transit is a look for the whole map. Set 65549 = 2 and 65605 = 0. The rest turns pale.
- For a selected line set 65550 = 4 and 65538 = 1. All others turn grey.

**Stations**

- Zoomed out there is a dot per line, or one white mark across all lines at an interchange. From zoom 15 on there is the sign of the system, the
  name and a row of badges.
- Stations are in kind 37, not in the tiles with places.
- The name shows only from the zoom in attribute 85 on. The dot does not wait for it.
- Most city buses have stops but **no line** in the tiles. Mark the stops then.

**Times**

- Departures are not in the tiles. They come with the place card (section 26).
- Live train positions: ask with the trip ids from the departures. Ask again 15 seconds after each answer. Only some cities have them: Washington
  and Boston do, the New York subway does not.
- All stops of one train with times is a request of its own. Start its time window in the past. If it starts now, a train that has just left is
  replaced by the next one without a word.

## 21. Hiking map, indoor maps and house numbers

**Hiking**

- Height lines (90): feet and metres are separate chapters. Every few lines one is thicker and has a number; the tile says which.
- Shaded hills (83): a grey ASTC picture, 128 = flat, first row = north. It darkens or lightens the land colours. It is not laid on top as grey.
- Match with 65659 = 1 **and** 65660 = 4. Without both, height lines match nothing.
- The iPhone shows this map only for places in a hiking area, trails and walking routes. Kind 88 says whether a point is in one.

**Indoor**

- One tile holds **all** floors on top of each other. Draw only one floor per building.
- Every building has a usual floor. Start with it, or with the first floor above ground if the usual one is below.
- Names are tied to a floor as well. Hide those of the other floors, or a plan has the shops of all levels on it.
- Standing 3D buildings cover the plan. Leave them out there.
- When a floor is chosen, all buildings of that place go to it. A building without that floor shows nothing.
- Set 65550 = 0 or no rooms match.
- The floor plan starts at label zoom 16, the rooms at 18.
- The place in focus is the one under the middle of the screen, or the nearest within a small distance.

**House numbers**

- **The tiles have none, except in Japan.** Ask the address lookup for the middle of each building: up to 400 per request.
- A building without an address gets the answer of its neighbour. Give each address only to the nearest building, and to none more than 45 metres
  away.
- Save the answer, so each area is asked once. Show the numbers from label zoom 16.

## 22. Camera and fingers

| Movement | Rule |
|---|---|
| Drag | The ground under the finger stays under it, also when tilted or raised |
| Flick | Slows down like an iPhone list: speed x 0.998 per millisecond, stops within 0.1 point |
| Pinch | Zooms around the middle of the fingers |
| Turn | Starts only after the fingers have twisted 5 to 10 degrees; more if they also pinched. Then it goes on without a jump |
| Tilt | Both fingers move up or down together |
| Past a limit | Gives a little, then eases back in 0.3 seconds |
| Double tap | Zooms one level in 0.25 seconds. The tapped spot stays in place |
| Double tap and slide | Zooms with one finger |
| Jump to a place | 0.2 to 1 second depending on the distance, ease in and out |
| Any touch | Stops a running movement |

- Decide between pinch and tilt after about 10 points of movement, by what both fingers do **together**. One finger always lags a little.
- Turned and tilted are two different things. Rules for 3D must ask for tilt. If they ask for "not straight", buildings and Flyover appear when somebody
  only turns the map.
- Because of double tap, a single tap has to wait 0.3 seconds.
- Zoom in and out by camera distance and not by zoom number. It looks even that way.
- For names, taps and route lines use exactly the camera the picture was drawn with. One picture of delay shows as swimming.
- When a card covers part of the screen, "middle of the map" means the middle of what is still visible.
- **App's choice:** a pinch goes on for a moment after a quick flick. The iPhone does not do this.

## 23. Loading, fading and saving tiles

**Never show a hole**

- If the right tile is missing, show the parent, up to 5 levels up, or the children that are there, up to 3 levels down.
- Keep what is on the screen until **all** needed layers of the new square are ready. Land without roads counts as not ready.
- The same goes for switching between road kinds 20 and 66.
- Places, buildings and lanes are optional. A square does not wait for them.

**Fading**

- The iPhone does not fade tiles. It fades names, icons and the change between flat and 3D.
- **App's choice:** tiles fade for half a second. The new one fades in on top during the first half, the old one goes out during the second. If both
  fade at the same time, the background shines through.
- A square at the edge of the screen with nothing under it appears at once. Do not fade it in.
- Change the style of the whole screen at the same moment, not tile by tile.
- A tile on its way out keeps the look it had. If it also changes style, road edges flash dark.
- In a mode without map tiles, such as satellite, nothing new covers the old ones. Clear them yourself.
- After a pause, limit the first time step of a fade. Otherwise the fade is over in one picture.

**Saving**

- Save the finished shapes and not only the download. Reading them back is much faster.
- Write to a second file and rename it, so a crash leaves no half tile.
- Put a format number in every file. Raise it when you change how tiles are built, or old mistakes stay on people's phones.
- Put kind, version and position in the name.
- Expect the system to empty your cache folder while the app runs. Create folders again when needed.

**Order of loading**

- Middle of the screen first, then outward.
- Drop requests for squares that are no longer needed before they start.
- Keep finished tiles for about 30 seconds after they leave the screen. People move back and forth.
- When a trip starts, load the tiles along the whole route, for places without signal. Delete them when it ends.

## 24. Speed, heat and memory

- **The graphics chip works through a whole tile even when only a corner is visible.** Split tiles into small blocks with a box around each and skip
  the blocks off screen. Draw a large tile once, not once per square it fills in for.
- **Draw nothing when nothing moves.** A still map needs no new pictures. In a parked car, twice a second is enough.
- Keep compass and scale bar from redrawing the whole screen with each map picture.
- Do not load tiles ahead that your own clean-up throws out again. Loading two levels up and dropping everything more than two levels away is an endless loop.
- Do not throw away your own copy of a letter once it is on the graphics chip. It is needed again when its place in the sheet was reused.
- Blur behind buttons: the blur of a normal UI toolkit cannot see a map that has its own drawing surface. Blur inside the map engine.
- Never hold back the first picture of the app until the map has drawn, if the map can only start after that picture. The app then stays blank.
- A picture from a software graphics driver on a computer proves little. It forgives missing bindings and may not know ASTC textures. Run a checker such as the
  Vulkan validation layers.
- 90 pictures a second is plenty. Use 60 in battery saver.
- Keep network, unpacking, building and names off the drawing thread. Limit how much is copied to the graphics chip per picture (this app: 6 ms).
- Prefer 16-bit numbers for corner points: positions in a tile fit into 8 bytes per corner.
- Limit graphics memory per layer. When the app goes to the background, free what can be loaded again.
- Unpack icons one at a time when first needed, and keep the sheet compressed.
- Reuse memory for letters and triangles. Asking for new memory per letter adds up to gigabytes on a short drive.
- Test speed on a real phone with a release build. An emulator shows whether something is drawn, not how fast.

## 25. Location dot and pins

**Dot**

| Part | Value |
|---|---|
| White circle | 22 pt |
| Blue centre | 16 pt, shrinks to 13 pt and back, 1.5 seconds each way |
| Uncertainty circle | Replaces the dot when it is at least 29 pt on screen **and** the position is at least 15 m vague |
| Compass wedge | Reaches 44 pt from the middle. Half its angle = compass error, between 20 and 90 degrees |

- On a tilted map it lies flat like a coin.
- It turns grey when there is no position any more, loses the wedge and stops pulsing.
- Glide between positions. Do not jump, except over long distances.

**Pins**

- The balloon grows out of the small icon: up in 0.4 seconds, slightly too far and back, then a swing of 9 to 18 degrees around its tip.
- The small icon underneath hides, or you see two.
- On closing it shrinks back into the icon. It does not just fade.
- Wait with the animation until the place is on the screen.

## 26. Search and place cards

Everything goes to `dispatcher.arpc`. No key is needed.

```
u16  1
text "en-US_US"            each text: u16 length, then UTF-8
text "com.apple.Maps"
text "26.1.23B85"          system version
u32  60                    what is asked for: places
u32  length
     protobuf message      numbers above are big-endian
```

| Request type | For |
|---|---|
| 1 | Search |
| 4 | Address of a point |
| 5 | Details of a place by its id |
| 10 | Suggestions while typing |
| 37 | Live train positions |
| 39 | All stops of one train |

**Rules**

- You list the parts you want ("components"): name 1, position 2, road access 3, address 5, rating 6, departures 11, text 22, floor 48, hours 64,
  photos 84 and so on. **Some parts come back empty unless you also send a filter for them, even an empty one.** Transit times need a time window.
- Always send the map area on screen. Results depend on it.
- **Positions of suggested addresses are rough**, up to 800 metres off. When one is chosen, search for its full text to get the exact place.
- **Address results have no id.** Do not throw them away for that. Make an id from the position.
- To find a station by its name, search for "name + sort", such as "14 St-Union Sq Subway station", and take the nearest result that has departures.
- The outline of a neighbourhood has a tile kind of its own (69) but needs an id that the search answer does not contain. Do not count on it.
- A suggestion for a business has only an id. Look it up with type 5.
- The answer contains the area to zoom to. Use it: a shop needs a close view, a park or a city a wide one.
- Distinguish the middle of a place from its **entrance on the road**. Directions go to the entrance. If they are apart, add a short walk.
- Time is counted in seconds from 1 January 2001. Add 978,307,200 for Unix time.
- Photos, ratings and reviews come from companies that want to be named. The answer says which one. Show it.
- Lists at airports (gates, food, restrooms) are searches limited to the id of the airport. Some words work and some do not: "Gate" does, "Gates"
  does not. Not every airport has an id.

## 27. Directions

Everything goes to `directions.arpc`, with the same envelope as search. What is asked for: **44** = route, **48** = update during the trip.

**The request**

- List of points: start, stops, end. Each needs its type set, or the answer is "invalid request".
- Way of travel: 0 car, 1 public transport, 2 walking, 3 cycling. **Public transport comes back in another part of the answer**, see below.
- Leaving later: put a time in the route attributes (field 11: 1 = seconds since 1 January 2001, 2 = 0 for "leave at" or 1 for "arrive by", 4 = the time now).
  Travel times then fit the traffic of that hour.
- Stops: put them in the list of points, between start and end.
- Things to avoid, and the direction the car is facing. Without the direction you are sent off backwards.
- **What your app can do.** Apple only sends what you say you support: lanes, alerts, stops, texts. If something is missing in the answer, look here
  first.
- Ask twice at the same time: once with street names as written, once as spoken. The screen needs one and the voice the other.
- Do not let the route wait for the spoken version. Show the route, and take the spoken names when they arrive.
- For updates during the trip you must send the packed route line back exactly as it came. Keep it; a decoded version is not enough.

**The answer, per route**

| Part | Use |
|---|---|
| Line with heights | Drawing and following. A point every 20 to 60 metres |
| Steps with a number for the sort of turn | Turn arrows and list |
| Texts for signs and for the voice, with the distance at which to use them | Guidance |
| Lanes per step | Lane arrows |
| Traffic along the line | Colours on the route |
| Hints for the camera | Lane changes, traffic jams |
| Height profile (`elevationProfile`) | The graph for walking and cycling: points, and the total climb and descent in centimetres |
| Rules for arriving | When the trip is over |

- With stops you get one piece per stop, each with its own steps.
- Car, walking and cycling routes are in `waypointRoutes`. **Public transport routes are in `suggestedRoutes`.** Those hold only numbers that point into `decoderData`,
  where the stations, stops, lines with their colours, entrances, walks and disruptions are.
  A route is the steps its `sections` name, in that order.
- The shape of the track between two stops is packed (`zilchPoints`, found through a step's `zilchIndex`). Read bits from the lowest bit of each byte; a number of
  several bits has its highest bit first:
  - 8 bits version (3 or 4). Then three or four small numbers, each written as *k* zero bits, a one, and *k* more bits: how many points, then the step size for
    longitude, latitude and, in version 4, height. Take 1 off each step size.
  - First point: 32 bits longitude, 32 bits latitude, in version 4 also 33 bits height, then 18 bits about the track.
  - Every next point: the change in longitude, latitude and, in version 4, height. Each is a sign bit, then ones up to the first zero (their count times 2 to the
    power of the step size), then as many bits as the step size. After that 2 bits: if they are not 1, another 18 bits about the track follow.
  - Latitude = number × 360 / 2³² − 90. Longitude = number × 360 / 2³², minus 360 from 180 up.
- To check it: the length of a piece is within a metre or two of the `distanceInMeters` of its step.
- Distances of traffic colours count from the start of the route in the first answer, and **from the car** in updates.
- Sentences come with gaps to fill in, such as the distance. Write distances like a person says them: "a quarter mile", "one and a half miles".

**Route line**

- Blue `#1197FF` with an edge of `#004DE9`. Other routes are paler (`#6EC1FC`).
- Slow parts: yellow `#FFC917`, red `#EF3839`, dark red `#681725`, with 20 metres of blending. Normal flow stays blue.
- It gets wider as you zoom in.
- Behind buildings, draw it again in a paler colour, so it stays visible.

## 28. Turn-by-turn navigation

**Finding the car on the route (driving)**

- Look at pieces within 1000 metres after the last known spot. Never at the whole route: routes cross themselves.
- The direction of travel must fit within 45 degrees plus the error of the direction.
- Score = 1 - distance / (GPS error + 50 m). Must be above 0.
- With an error above 200 metres, keep the last spot.
- Walking and cycling need their own rules. Direction is unreliable there; look at the last 60 positions together.

**Leaving the route**

- Off the route = the fifth miss in a row.
- Ask for a new route only after 25 metres and 3 seconds since the last one, and at most 5 times in 30 seconds.
- Starting in a car park is not "off the route". Wait until the driver reaches it.
- Keep showing the old route until the new one is here.

**No GPS**

- After 3 seconds without a position on the route, let the car move on by itself, but not past the next turn. The iPhone does this in tunnels, by
  the travel times of the route.
- Go back to real positions only when one is good: error up to 65 metres, with speed and direction.

**Arriving and stops**

- Use the rules in the answer. If there are none: less than 10 metres left, or within 30 metres of the end.
- The trip does not end by itself. The driver ends it.
- At a stop, wait. Go on when the car has left: more than 75 % of (125 metres + the distance between the arrival point and the stop).
  Have a button for it too.

**During the trip**

- Send an update every 120 seconds: new times, alerts and better routes.
- For alerts you must say you can show them. An alert has a stretch where it is valid, a time on screen (20 seconds) and a rank. Show one at a time.
- If you say you support reports by users, you get questions ("Crash still there?") instead of alerts.

**Camera**

- The angles are not fixed numbers in code. They are in the stylesheet `scene-...styl`, about 300 cameras for all situations.
- Choose by distance to the turn (steps at 20, 100, 180, 310, 500, 1300 and 2400 metres), sort of turn, sort of road, how winding the road is, and
  2D or 3D.
- Angles in that file are stored in eighths of a degree.
- The camera must frame the road ahead and the next turn. The car's place on the screen follows from that.
- Turns close together are framed as one group.
- **Do not stop at each GPS position.** Start each new movement with the speed the camera already has.
- Starting a trip is one movement of 1.5 seconds. Aim it at the moving target; do not start again with every position.
- Traffic is shown on trips by car and bike, not on foot.

**Around it**

- The map colours change: map mode 3, emphasis 1.
- **App's choice:** arrows at turns stay on while driving. The iPhone shows them on foot and when paging through the steps.
- Hide the normal location dot during a trip.
- Keep the screen on. Go on in the background, with the next turn in the notification.
- Save the trip, so it can go on after the app was closed. Save the choices with it, such as avoiding tolls.
- Use positions from GPS, Wi-Fi and cell together. GPS alone can take long for the first one.

## 29. Voice

You get good sentences from Apple and have to speak them yourself.

- **Any text-to-speech works.** The phone's own voice is free, works offline and is enough to start with. A cloud voice sounds better, but costs
  money, needs the internet and needs a key.
- **Never put the key of a voice service in the app.** Put a small server in between.
- With a cloud voice, fetch all sentences when the route arrives and save them. Fetching at the turn is too late.
- Always have the phone's voice as a fallback. If the good voice is not ready in time (this app waits 4 seconds), speak with the other one.
- Take the spoken form of street names, not the written one. "St" can be Street or Saint.
- Do not let one sentence cut off another. Keep a short queue and drop the oldest.
- Lower other audio while speaking. Stop for a phone call, and say the sentence again afterwards if it still matters.
- Tell the system that this is navigation speech, so it goes to the right speaker and Bluetooth device.
- Choose the moment by speed and distance: the texts come with the distance at which they fit.
- After a new route, throw away waiting sentences of the old one.
- Offer: on, alerts only, off.

## 30. Offline maps

1. Send the area, the language and the wanted layers to `api/sizeForRegion` for the size and to `api/batchesForRegion` for the list of pieces. Send
   the plain protobuf with the content type `application/x-protobuf`.
2. Download the pieces. Each is a gzip-packed cpio archive.
3. Unpack them. The name of an entry is its key.

| Layer | Content |
|---|---|
| 9 | Map tiles |
| 3 | Places and search |
| 33-36 | Roads for routing (needs a route planner of your own) |

- Tiles inside have the key: kind (4 bytes), then zoom << 59 | x << 29 | y (8 bytes).
- **Not included: detailed streets and lanes (58), raised roads (66), floor plans (30) and satellite (7).** Use the flat roads (20) there, and do not
  wait for the missing ones: that also holds up the tiles that are on the phone.
- Search is an index of words. It is one large file: about 87 MB unpacked for a county. Work from file to file, not in memory.
- Areas share pieces. Delete a piece only when no area needs it any more.
- Apple's server refuses very large areas: 4 degrees works, 8 does not.
- The app must be able to start without internet. That includes the version list and the stylesheet: keep the last good ones.

## 31. Look Around

- Find panoramas with the coverage tile at zoom 17 on `gspe76-ssl`. Load the 3 x 3 squares around the place and take the nearest within 150 metres.
- A panorama is six HEIC pictures from `gspe72-ssl`, with their own signing.
- Each picture comes with its lens and direction. Use these numbers to project them on a ball. Treating them as a plain cube leaves visible seams.
- The code is `LookAroundClient.kt` and `PanoRenderer.kt`.

---

## 32. A good order to build in

Each step can be seen on the screen before the next one starts.

1. Load the version list and sign a request. Get one kind 1 tile.
2. Unpack it and draw its areas in any colour.
3. Read the stylesheet. The areas get their real colours.
4. Add roads (20): edges, then fills.
5. Move and zoom. Choose tiles, keep parents until children are ready.
6. Save finished tiles.
7. Names and icons (68), with ranking.
8. Buildings (73), flat.
9. Tilt and turn. Then 3D buildings.
10. Detailed streets (58, 60, 61) and raised roads (66).
11. The globe.
12. Search, place cards, pins, location dot.
13. Directions, then navigation, then voice.
14. Traffic, transit, satellite, Flyover, hiking, indoor and offline, in any order.

Get steps 1 to 6 really right. Everything later stands on them.

If you have to choose what to leave out: Flyover, indoor, hiking and landmarks are each a lot of work and nothing else depends on them.

## 33. What to check, and where

Places that show whether a rule was followed:

| Place | Look at |
|---|---|
| Manhattan | Everything at once: buildings, lanes, names, speed |
| Queensboro Bridge, New York | Decks, ramps, heights, route on the bridge |
| Brooklyn, elevated trains | Rails above the street |
| A large highway interchange | Which ramp is on top. No dots from pillars |
| Rehoboth Beach, Delaware | Streets must stay visible outside detailed cities |
| Norfolk, Virginia | Buildings with a base of 0 |
| Las Vegas or Madrid | High ground: touches, pins and tile choice in 3D |
| Vondelpark, Amsterdam | Deep green of parks, size of trees |
| Toronto, CN Tower | Size and texture of landmarks |
| London | Traffic on the left, transit signs |
| Tokyo | Block and house numbers, other writing |
| JFK airport | Floors |
| Yosemite | Height lines, mountains, hiking areas |
| Washington, D.C. | Live trains |
| The date line and both poles | Edges of the world |

Also try:

- No internet at the start, and losing it in the middle.
- Fast zooming in and out, ten times.
- A tilted **and** turned map. Many mistakes only show there.
- The app in the background for an hour, then back.
- A route that crosses itself, starts in a car park or goes through a tunnel.
- "Loaded without an error" is not the same as "looks right". Compare with an iPhone at the same place and zoom, and mind the zoom numbers.

## 34. Where to find it in this code

All paths start at `core-app/app/src/main/cpp/` unless another folder is named.

| Topic | Files |
|---|---|
| Version list, signing | `apple_tiles.cpp` |
| Tile format, points | `vmp4.cpp`, `vertex_pool.cpp` |
| Stylesheet | `style.cpp` |
| Materials, globe colours | `ground.cpp` |
| Shapes for all layers | `mesh.cpp` |
| Street, model and building formats | `renderer-core/` at the top of the repository |
| Tile loading, choice of layers | `core.cpp`, `coverage_plan.hpp`, `detail_coverage.hpp` |
| Drawing order | `vk_renderer.cpp`, `shaders/` |
| Fades | `tile_fade.hpp`, `sat_fade.hpp` |
| Camera and touch | `camera.cpp`, `globe.cpp` |
| Names | `text_engine.cpp`, `label_gpu.cpp`, `label_layout.hpp` |
| Buildings, landmarks, light | `solid_mesh.cpp`, `building_look.hpp`, `landmark.cpp`, `street_light.hpp` |
| Heights | `elevation_raster.cpp`, `sat_heights.cpp`, `route_drape.cpp` |
| Satellite, Flyover | `satellite.cpp`, `sat_gpu.cpp`, `flyover.cpp`; downloads in `kotlin/com/iosmaps/rea/flyover/` |
| Traffic, transit | `traffic.cpp`, `transit.cpp`; readers in `core-app/navcam/src/` |
| Hiking, indoor, house numbers | `hiking.cpp`, `indoor.cpp`, `house_numbers.cpp` |
| Directions, trip | `apple_directions.cpp`, `nav_engine.cpp`, `nav_session.cpp` |
| Navigation camera, alerts, walking and cycling | `core-app/navcam/src/` |
| Navigation screen, voice, background | `kotlin/com/iosmaps/core/nav/` |
| Search, place cards | `kotlin/com/iosmaps/rea/` and `kotlin/com/example/applemaps/map/` |
| Offline | `core-app/navcam/src/offline.rs`, `offline_search.rs`, `OfflineMaps.kt` |
| Checks that run without a phone | `core-app/hostcheck/` |
