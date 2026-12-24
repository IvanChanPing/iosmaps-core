// puck.hpp — the blue location dot of the browse map with its accuracy ring and compass wedge (owner item 7). Everything about how it
// looks and moves is Rust (core-app/navcam/src/puck.rs, numbers from Apple's code); this is the C++ door to it. Used by core.cpp under its
// mutex: location / heading from the app, frame once per drawn map frame. Checks: cargo test; navcam/examples/puck_picture.rs draws it for
// comparing with a screenshot of the real app.
#pragma once
#include "marks_gpu.hpp"
#include <vector>
namespace iosmaps::core {
class LocationPuck {
public:
    LocationPuck();
    ~LocationPuck();
    LocationPuck(const LocationPuck&) = delete;
    LocationPuck& operator=(const LocationPuck&) = delete;
    // nowS: any steady clock. lat / lon degrees; accuracyM: how far off the location may be.
    void location(double nowS, double lat, double lon, double accuracyM);
    void heading(double nowS, double degrees, double accuracyDeg);   // accuracy < 0 = no compass
    void hide();
    void lost();   // no location any more: grey until the next location()
    struct Camera { double pixelsPerWorld, bearing, pitch, distanceM, density; };
    // false = nothing to show. waitS = seconds until the picture changes by itself (0 = next frame). triangles: pixels around the dot's place.
    bool frame(double nowS, const Camera& cam, double& lat, double& lon, double& waitS, std::vector<MarkFrame::Corner>& triangles);
private:
    void* puck_;
    double lat_ = 0;
};
}  // namespace iosmaps::core
