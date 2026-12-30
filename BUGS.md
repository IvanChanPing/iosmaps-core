# Known bugs

## Parked: zoom-out clip expansion restarts opacity against an older fade clock

Recorded 2026-12-26 12:05 UTC. **Parked by the user: do not start work on this item until the user explicitly asks.** This note is for future project readers, including Claude; it is not an assignment or a request to run anything now.

In `core-app/app/src/main/cpp/tile_fade.hpp`, `TileFades::select` can keep the same source tiles but enlarge their geographic clips during zoom-out:

1. `sameSources` compares source identities, so the existing group clock is reused.
2. `before()` requires an old clip to contain the new clip. Smaller old clips cannot seed the enlarged pieces, so their arrival opacity restarts at zero.
3. `advance()` fades retained pieces out using the older group clock while the replacement pieces are still becoming opaque.

The captured transition goes from native zoom 20 to 19.5, with clip level z19 changing to z18. All 28 incoming pieces keep stage 17 and the same source identities/family, but none has a containing old clip. Frame 28 has retained opacity 0.60 and incoming opacity 0.0667; frame 29 has 0.20 and 0.4667. By frame 30 the retained pieces are disabled while incoming opacity is only 0.8667.

Evidence: [native trace run 51942258264](https://github.com/IvanChanPing/iosmaps-core/actions/runs/51942258264), public build 218, source `ecb03075a2f11d1009b27d5d0b912784e5911403`; 79 selection snapshots and 94 presentation-copy snapshots decoded, 93 successful Vulkan presents, no Frida errors. The source notes are in [e1ad6c9](https://github.com/IvanChanPing/iosmaps-core/commit/e1ad6c94ae540e1c0f1c4cffb6737a0a8e0eb061).

Retained evidence on the shared data volume: `/mnt/HC_Volume_105518598/tmp/layer-flash-51942258264/trace-finding.json`, `decoded-fades.json`, and the original recordings. Artifact ID: `17910291604`. The driver exercised real pans and supported camera URL zooms; this is not yet a physical pinch reproduction or an explanation for every reported phone flash. No behavioral correction is included in this note.
