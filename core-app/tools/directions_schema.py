#!/usr/bin/env python3
"""directions_schema.py — writes app/src/main/cpp/data/directions_schema.json, the protobuf schema table the C++ Apple
directions client (apple_directions.cpp) encodes and decodes with. Same traversal as the test app's generate_schema.py
(iosmaps-nav-screens AppleDirectionsSchema.java): the effective descriptors embedded in the box navroute *_pb2.py (iOS
geo.DirectionsRequest / DirectionsResponse + path codec), field arrays [number, name, type, repeated, packed, ref].
Invocation: python3 -B tools/directions_schema.py [AppleDirectionsSchema.java to compare against]. Deterministic output.
"""
import json, pathlib, re, sys
sys.dont_write_bytecode = True
SRC = pathlib.Path('/mnt/HC_Volume_105518598/agent-work/navroute')
sys.path.insert(0, str(SRC))
import directions_pb2 as d, path_pb2 as p, compressed_path_pb2 as c
messages, enums = {}, {}
def visit(m):
    if m.full_name in messages: return
    fields = []; messages[m.full_name] = fields
    for f in sorted(m.fields, key=lambda f: f.number):
        ref = f.message_type.full_name if f.message_type else f.enum_type.full_name if f.enum_type else ''
        fields.append([f.number, f.name, f.type, f.is_repeated, f.is_packed, ref])
        if f.message_type: visit(f.message_type)
        if f.enum_type: enums[ref] = {'closed': f.enum_type.is_closed, 'values': {str(v.number): v.name for v in reversed(f.enum_type.values)}}
for m in (d.DirectionsRequest, d.DirectionsResponse, p.RoutingPathLeg, c.CompressedPath): visit(m.DESCRIPTOR)
# Trip updates and traffic alerts (request type 48): not in the navroute descriptors. Numbers read from Apple's writers, GeoServices 24B156
# (GEOETATrafficUpdateRequest 0x190646f70, ...WaypointRoute 0x1906d0600, GEOTrafficBannerText 0x1911284d0, GEOClientCapabilities); only what
# the app sends or reads.
def add(name, *fields):
    old = {f[0]: f for f in messages.get(name, [])}
    for number, field, kind, repeated, ref in fields: old[number] = [number, field, kind, repeated, False, ref]
    messages[name] = [old[k] for k in sorted(old)]
U32, BOOL, STR, MSG, BYTES, DBL = 13, 8, 9, 11, 12, 1
add('geo.ETATrafficUpdateRequest', (1, 'currentUserLocation', MSG, False, 'geo.Location'), (2, 'routeAttributes', MSG, False, 'geo.RouteAttributes'),
    (3, 'includeBetterRouteSuggestion', BOOL, False, ''), (6, 'clientCapabilities', MSG, False, 'geo.ClientCapabilities'),
    (7, 'directionsResponseID', BYTES, False, ''), (8, 'sessionID', MSG, False, 'geo.SessionID'), (12, 'sessionState', BYTES, False, ''),
    (19, 'maxAlternateRouteCount', U32, False, ''), (20, 'tripID', BYTES, False, ''), (21, 'requestingAppId', STR, False, ''),
    (22, 'sessionRelativeTimestamp', DBL, False, ''), (23, 'waypointRoute', MSG, False, 'geo.ETATrafficUpdateWaypointRoute'),
    (25, 'displayedBannerId', STR, False, ''), (26, 'etauResponseID', BYTES, False, ''), (27, 'waypointTypeds', MSG, True, 'geo.WaypointTyped'))
add('geo.ETATrafficUpdateResponse', (1, 'status', U32, False, ''), (3, 'sessionState', BYTES, False, ''), (6, 'responseId', BYTES, False, ''),
    (11, 'waypointRoute', MSG, False, 'geo.ETATrafficUpdateWaypointRoute'))
add('geo.ETATrafficUpdateWaypointRoute', (1, 'identifier', U32, False, ''), (2, 'routeLegs', MSG, True, 'geo.ETARoute'),
    (4, 'traversalTimes', MSG, False, 'geo.TraversalTimes'), (6, 'trafficBannerTexts', MSG, True, 'geo.TrafficBannerText'),
    (7, 'newWaypointRoutes', MSG, True, 'geo.WaypointRoute'), (9, 'userOffsetCm', U32, False, ''))
add('geo.ETARoute', (2, 'steps', MSG, True, 'geo.ETAStep'), (23, 'originWaypointInfo', MSG, False, 'geo.WaypointInfo'),
    (24, 'destinationWaypointInfo', MSG, False, 'geo.WaypointInfo'), (27, 'pathLeg', BYTES, False, ''))
add('geo.ETAStep', (1, 'stepID', U32, False, ''), (2, 'expectedTime', U32, False, ''), (8, 'distanceCm', U32, False, ''))
add('geo.WaypointRoute', (17, 'rerouteBannerText', MSG, True, 'geo.TrafficBannerText'))
add('geo.TrafficBannerText', (4, 'bannerLargeText', MSG, True, 'geo.FormattedString'), (5, 'bannerSmallText', MSG, True, 'geo.FormattedString'),
    (24, 'triggerRange', MSG, False, 'geo.TriggerPointRange'), (26, 'priority', U32, False, ''), (27, 'minDisplayTime', U32, False, ''),
    (28, 'overlapDelayTime', U32, False, ''), (32, 'cameraInput', MSG, False, 'geo.CameraInput'), (34, 'type', U32, False, ''))
add('geo.TriggerPointRange', (1, 'showAtPoint', MSG, False, 'geo.TriggerPoint'), (2, 'hideAtPoint', MSG, False, 'geo.TriggerPoint'), (3, 'displayTime', U32, False, ''))
add('geo.TriggerPoint', (2, 'distanceToEndCm', U32, False, ''))
add('geo.CameraInput', (1, 'eventPositions', MSG, True, 'geo.LatLng'), (2, 'cameraStyling', MSG, False, 'geo.StyleAttributes'))
add('geo.ClientCapabilities', (57, 'supportsBannerQueuing', BOOL, False, ''), (64, 'supportsDodgeballCameraInput', BOOL, False, ''),
    (100, 'supportsBannerQueuingDirections', BOOL, False, ''))
data = json.dumps({'messages': messages, 'enums': enums}, ensure_ascii=True, separators=(',', ':'), sort_keys=True)
out = pathlib.Path(__file__).resolve().parent.parent / 'app/src/main/cpp/data/directions_schema.json'
out.write_text(data)
print(f'wrote {out} bytes={len(data)} messages={len(messages)} enums={len(enums)}')
if len(sys.argv) > 1:   # parity with the Java table the golden-tested Java port used
    java = pathlib.Path(sys.argv[1]).read_text()
    joined = ''.join(json.loads(s) for s in re.findall(r'b\.append\(("(?:[^"\\]|\\.)*")\);', java))
    was = json.loads(joined)   # the Java port has no alerts: every field it knows must still be the same, except the ones made repeated above
    lost = [(m, f) for m, fs in was['messages'].items() for f in fs if f not in messages[m] and f[1] not in ('rerouteBannerText', 'bannerLargeText', 'bannerSmallText')]
    assert not lost and all(enums[k] == v for k, v in was['enums'].items()), lost
    print('holds everything of', sys.argv[1])
