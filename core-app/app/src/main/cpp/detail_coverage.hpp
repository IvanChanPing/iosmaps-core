#pragma once
// detail_coverage — iOS "regional detailed streets" coverage (style 61, chapter 103 'DVem'), the map that decides where iOS
// Maps switches to its DaVinci (3D city) mode. Item 4 / item 16, 2026-12-21.
//
// iOS (memory reference_ios_davinci_detail_switch_rule_2026_12_08, decoder /tmp/cx-dmgates/decode61.py, Codex metadata-parser
// read of VectorKit 24B156): style 61 exists only at manifest zoom 7. Chapter 103 (VMP4 compression byte handled by
// readTileChapter) = 'DVem', u32 version (21), f32 minElevation, f32 maxElevation, u16 N (1024), N*N u16 elevations, then the
// bit0 plane (N*N bits, MSB first, row-major, y southward) and the bit1 plane straight after it in the same bit stream.
// bit1 = regional detailed streets: DaVinci mode is desired only where it is 1; a cell not loaded yet counts as 0 (iOS:
// flags 0 = unavailable/waiting -> normal map).
// Verified 2026-12-21 on real tiles: Rehoboth DE 7/37/49 cell (307,48) bit1 = 0 (iOS sim shows no 3D button there);
// Vondelpark 7/65/42 cell (748,74) bit1 = 1; Manhattan 7/37/48 cell (710,106) bit1 = 1 (12-08).
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace iosmaps::core::coverage61 {

struct Plane {
    std::uint32_t n = 0;
    std::vector<std::uint8_t> bit1;   // N*N bits, MSB first, row-major (y southward)
    bool at(std::uint32_t x, std::uint32_t y) const {
        const std::uint64_t i = std::uint64_t(y) * n + x;
        return (bit1[i >> 3] >> (7 - (i & 7))) & 1u;
    }
};

// Decodes chapter 103 (already decompressed). Throws std::runtime_error on any layout mismatch.
inline Plane decode(const std::vector<std::uint8_t>& p) {
    if (p.size() < 18 || std::memcmp(p.data(), "DVem", 4) != 0) throw std::runtime_error("DVem: bad magic");
    std::uint32_t version = 0; std::memcpy(&version, p.data() + 4, 4);
    std::uint16_t n = 0; std::memcpy(&n, p.data() + 16, 2);
    if (version < 16 || n == 0) throw std::runtime_error("DVem: bad version or size");
    const std::uint64_t cells = std::uint64_t(n) * n, start = 18 + 2 * cells;
    if (p.size() != start + (2 * cells + 7) / 8) throw std::runtime_error("DVem: size mismatch");
    Plane out; out.n = n; out.bit1.assign((cells + 7) / 8, 0);
    for (std::uint64_t i = 0; i < cells; ++i) {   // bit1 plane starts at bit index `cells` of the stream (not byte aligned)
        const std::uint64_t k = cells + i;
        if ((p[start + (k >> 3)] >> (7 - (k & 7))) & 1u) out.bit1[i >> 3] |= std::uint8_t(0x80u >> (i & 7));
    }
    return out;
}

// Cell of world point (wx, wy in 0..1 Mercator, y southward) inside tile (z, tx, ty), clamped like decode61.py.
inline void cellOf(const Plane& pl, int z, std::uint32_t tx, std::uint32_t ty, double wx, double wy, std::uint32_t& cx, std::uint32_t& cy) {
    const double s = std::ldexp(1.0, z);
    const auto c = [&](double v) { return std::uint32_t(std::fmin(std::fmax(std::floor(v * pl.n), 0.0), double(pl.n - 1))); };
    cx = c(wx * s - tx); cy = c(wy * s - ty);
}

}  // namespace iosmaps::core::coverage61
