#pragma once
// night: the night side of the satellite globe (owner 2026-12-25 "Do 1-3": night view like the iPhone). Maths in core-app/navcam/src/sun.rs.
// Used by vk_renderer.cpp drawTiles, once per picture in satellite mode; sat.vert / sat.frag mix the city lights in, sky_atmo.vert dims the ring.
extern "C" {
void satellite_sun_direction(double unixSeconds, double* out3);   // unit vector Earth centre -> sun, same axes as globe::View
double satellite_night_strength(double altitudeMetres);           // 0 up to 7,000 km, 1 from 8,500 km
}
