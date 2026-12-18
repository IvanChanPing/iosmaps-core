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
data = json.dumps({'messages': messages, 'enums': enums}, ensure_ascii=True, separators=(',', ':'), sort_keys=True)
out = pathlib.Path(__file__).resolve().parent.parent / 'app/src/main/cpp/data/directions_schema.json'
out.write_text(data)
print(f'wrote {out} bytes={len(data)} messages={len(messages)} enums={len(enums)}')
if len(sys.argv) > 1:   # parity with the Java table the golden-tested Java port used
    java = pathlib.Path(sys.argv[1]).read_text()
    joined = ''.join(json.loads(s) for s in re.findall(r'b\.append\(("(?:[^"\\]|\\.)*")\);', java))
    assert joined == data, 'schema differs from the Java table'
    print('identical to', sys.argv[1])
