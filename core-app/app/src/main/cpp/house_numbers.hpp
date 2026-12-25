#pragma once
// house_numbers: the numbers on the buildings, layer 9 (owner 2026-12-25 "house numbers"). Apple's tiles have none outside Japan, so Apple's
// address lookup is asked once per building tile and the answer is saved. The Rust half (core-app/navcam/src/house_numbers.rs) writes the
// request, reads the answer and gives every address to one building; core.cpp numbersWorker does the downloads.
#include "camera.hpp"
#include "mesh.hpp"
#include "../../../../../renderer-core/bldg142.hpp"
#include <functional>
#include <string>
#include <vector>
namespace iosmaps::core::numbers {
struct Spot { float x, y; std::string text; };   // tile units, y up (as every decoded tile)
// The middle of every building that starts in this tile (buildings on the edge are in both tiles), without sheds (under 30 square metres, OURS).
std::vector<std::array<float, 2>> buildings(const iosmaps::BuildingTopology& topology, const TileKey& key);
// `post` sends one request body and returns the answer, empty = failed. False: a request failed, nothing usable.
bool find(const std::vector<std::array<float, 2>>& middles, const TileKey& key,
          const std::function<std::vector<std::uint8_t>(const std::string&)>& post, std::vector<Spot>& out);
std::vector<std::uint8_t> save(const std::vector<Spot>& spots);
bool load(const std::vector<std::uint8_t>& file, std::vector<Spot>& out);
// Names only, in Apple's own style for house numbers (type 190, styles SubMuni-BuildingNumber 4928.. of the stylesheet).
TileMesh build(const std::vector<Spot>& spots, std::shared_ptr<const style::Sheet> sheet);
}  // namespace iosmaps::core::numbers
