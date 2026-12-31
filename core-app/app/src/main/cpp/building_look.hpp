#pragma once
// building_look — how a building gets its colour (owner 2026-12-25 "Buildings in their own colours").
// APPLE: every building of a style-73 tile has a colour of its own and names a DvMt material. ground_fragment (DaVinci::colorCorrection, metallib
// 24B156) takes the own colour as plain numbers, splits it into brightness and hue, moves the brightness into the material's key-22 range, scales
// the hue by its key-21 range, and multiplies by the material colour (key 27) and the light. Each range has its own values per zoom.
// Checked against seven iPhone pictures (map zoom 16-19, about 1,100 roofs): typical error 0.6 of 255.
// The tile keeps the own colours; the shaders (building_colour in map.vert, map_globe.vert, solid.vert, solid_globe.vert) do the rest with three
// numbers per material, so zooming never rebuilds a tile.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace iosmaps::core {
inline constexpr std::size_t kBuildingSlots = 3;   // materials per tile that keep their own values: the three with the most buildings
struct BuildingTone {
    // Defaults = Apple's most common material close up; used when a file cannot be read.
    std::array<float, 3> rgb{247 / 255.f, 247 / 255.f, 241 / 255.f};   // screen values
    float alpha = 1;
    std::array<float, 2> light{.6f, 1.f}, strength{.03f, .8f};
};
struct BuildingLook {
    bool own = false;   // true: Apple's detailed city, flat buildings show their own colours and have no outline; false: the stylesheet's grey ones
    std::array<std::array<std::array<BuildingTone, kBuildingSlots>, 24>, 2> tones{};   // [0 browsing, 1 on a trip][style zoom][slot]
};
inline BuildingTone mixTones(const BuildingTone& a, const BuildingTone& b, float t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    const auto m = [t](float x, float y) { return x + (y - x) * t; };
    BuildingTone o;
    for (int i = 0; i < 3; ++i) o.rgb[i] = m(a.rgb[i], b.rgb[i]);
    for (int i = 0; i < 2; ++i) { o.light[i] = m(a.light[i], b.light[i]); o.strength[i] = m(a.strength[i], b.strength[i]); }
    o.alpha = m(a.alpha, b.alpha);
    return o;
}
// zoom: anywhere between two whole style zooms; trip: 0..1.
inline BuildingTone toneAt(const BuildingLook& look, std::size_t slot, double zoom, float trip) {
    zoom = std::clamp(zoom, 0.0, 23.0);
    const auto low = std::size_t(zoom), high = std::min<std::size_t>(low + 1, 23);
    const float part = float(zoom - double(low));
    const auto at = [&](int k) { return mixTones(look.tones[k][low][slot], look.tones[k][high][slot], part); };
    return trip <= 0 ? at(0) : trip >= 1 ? at(1) : mixTones(at(0), at(1), trip);
}
// Three whole numbers below 2^24, which a float holds exactly: colour, brightness range (12 bits each), strength range and opacity (8 bits each).
inline void packTone(const BuildingTone& t, float* out) {
    const auto n = [](float v, int most) { return std::uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * float(most))); };
    out[0] = float(n(t.rgb[0], 255) << 16 | n(t.rgb[1], 255) << 8 | n(t.rgb[2], 255));
    out[1] = float(n(t.light[0], 4095) << 12 | n(t.light[1], 4095));
    out[2] = float(n(t.strength[0], 255) << 16 | n(t.strength[1], 255) << 8 | n(t.alpha, 255));
}
// Own colour + slot in the direction bytes of a flat building's corner (a filled area has no direction). map.vert reads them back.
inline std::array<std::int16_t, 2> packOwn(const std::uint8_t* rgb, std::uint8_t slot) {
    return {std::int16_t(std::uint16_t(rgb[0] | rgb[1] << 8)), std::int16_t(std::uint16_t(rgb[2] | slot << 8))};
}
}  // namespace iosmaps::core
