// geoid_data.cpp — the EGM96 grid embedded in the app (data/egm96_grid.bin, made by tools/egm96_convert.py from VectorKit
// 24B156 egm96.bin). Kept apart from geoid.cpp so the host check can supply the same bytes from the file instead.
#include "geoid.hpp"

namespace {
const unsigned char kGrid[] = {
#include "egm96_grid.bin.inc"
};
}  // namespace

void geoid::gridBytes(const unsigned char*& data, std::size_t& size) { data = kGrid; size = sizeof kGrid; }
