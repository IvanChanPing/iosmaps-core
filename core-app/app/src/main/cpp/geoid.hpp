// geoid.hpp — EGM96 geoid undulation, as iOS VectorKit uses it for route-line heights.
// iOS: md::GeoidModel::getUndulation 0x1b6b20dfc over the bundle resource egm96.bin (loader 0x1b6be6dcc); added to each route
// point's altitude by StandardRouteElevationSource::elevationForCoordinate 0x1b6b20c0c and
// -[GEOComposedRoute _applyAltitudeCorrectionIfNecessary:] 0x1b6a7c030. Data: cpp/data/egm96_grid.bin (tools/egm96_convert.py,
// same values as Apple's file). Verification: hostcheck/geoid_check.cpp (values decoded from Apple's file, EGM96 grid agrees
// within 1.5 cm).
#pragma once
#include <cstddef>

namespace geoid {
// Metres from the WGS84 ellipsoid up to the geoid at (lat, lon) in degrees; 0 when the grid is missing or invalid.
float undulation(double lat, double lon);
// The packed grid (egm96_grid.bin bytes). Defined by geoid_data.cpp in the app, by the host check in tests.
void gridBytes(const unsigned char*& data, std::size_t& size);
}  // namespace geoid
