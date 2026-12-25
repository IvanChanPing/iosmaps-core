# Changelog

- Satellite: real mountains. Tilt the map and the ground rises to its true height from Apple's own height tiles; nearer ridges hide what is behind them, and the camera, pins, routes and 3D city models stand on the same ground.
- Adds a transit tile reader (navcam::transit) and a transit_dump example; transit lines are read but not drawn yet.

- 2026-12-25 17:15 — Keep outgoing tile styles stable while replacements fade in, preventing dark road-edge flashes during zoom transitions; native capture checks preserve the final map appearance.
