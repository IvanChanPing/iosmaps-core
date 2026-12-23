#!/usr/bin/env python3
# SCRIPTLOOKUP_OK: same stdlib lzma/struct decode verified this session on Apple's egm96.bin (tmp/egm96-check/dec.py, matched EGM96 grid)
"""egm96_convert.py — turn VectorKit's egm96.bin (iOS 24B156) into cpp/data/egm96_grid.bin for geoid.cpp.

Purpose: iOS raises every route-line point by the EGM96 geoid undulation (GeoidModel::getUndulation 0x1b6b20dfc, data from
the VectorKit bundle resource "egm96.bin", loader 0x1b6be6dcc). Apple's file stores the grid as xz/LZMA int16 deltas; the
Android NDK has zlib but no xz, so this tool re-packs the SAME values (no resampling) as zlib absolute int16.

Input  (Apple, little-endian): "HGRD", u32 version, f32 latMin latMax latStep lonMin lonMax lonStep offset scale,
       u32 flags, u32 xzLength, then xz bytes = int16 deltas, running sum (wraps at 16 bits) = grid value.
Output (ours, little-endian):  Apple's first 40 bytes unchanged, u32 rows, u32 cols, u32 zlibLength, zlib(int16 values),
       row 0 = latMax, column 0 = lonMin (the order getUndulation indexes).
Usage: python3 -I egm96_convert.py <VectorKit.framework/egm96.bin> <out egm96_grid.bin>
"""
import lzma
import struct
import sys
import zlib


def main(src, dst):
    b = open(src, "rb").read()
    if b[:4] != b"HGRD":
        raise SystemExit("not an HGRD file")
    lat_min, lat_max, lat_step, lon_min, lon_max, lon_step, _off, _scale = struct.unpack("<8f", b[8:40])
    _flags, xz_len = struct.unpack("<2I", b[40:48])
    raw = lzma.decompress(b[48:48 + xz_len])
    deltas = struct.unpack("<%dh" % (len(raw) // 2), raw)
    rows = round((lat_max - lat_min) / lat_step) + 1
    cols = round((lon_max - lon_min) / lon_step) + 1
    if rows * cols != len(deltas):
        raise SystemExit("grid size %d != rows*cols %d" % (len(deltas), rows * cols))
    values, s = [], 0
    for d in deltas:
        s = (s + d + 32768) % 65536 - 32768
        values.append(s)
    packed = zlib.compress(struct.pack("<%dh" % len(values), *values), 9)
    with open(dst, "wb") as out:
        out.write(b[:40] + struct.pack("<3I", rows, cols, len(packed)) + packed)
    print("rows=%d cols=%d values=%d zlib=%d bytes" % (rows, cols, len(values), len(packed)))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
