// apple_directions_schema.cpp — the protobuf schema table for apple_directions.cpp: data/directions_schema.json (written by
// tools/directions_schema.py, identical to the test app's AppleDirectionsSchema.java table), embedded by CMake as bytes.
#include "apple_directions.hpp"

namespace iosmaps::core::directions {
namespace {
const char kSchema[] = {
#include "directions_schema.json.inc"
};
}  // namespace
std::string_view schemaText() { return std::string_view(kSchema, sizeof kSchema); }
}  // namespace iosmaps::core::directions
