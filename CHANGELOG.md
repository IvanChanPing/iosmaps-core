# Changelog

- 2026-12-28 UTC — (source only) Tunnel beacons, part two of the test. The app now asks for all its permissions together, once, the first time you open it: location, nearby devices (for these beacons) and notifications (for the next turn). While the switch is off, it checks in the background, only on a drive through one of these tunnels, whether the beacons work, and then sends us just the word "yes" or "no". No location and nothing about you or your phone.

- 2026-12-28 UTC — (source only) New test, off by default: "Tunnel beacons". In the road tunnels of New York the app can listen to the Bluetooth beacons on the tunnel walls, so your position keeps up where there is no GPS. To try it, open your profile and switch it on under Driving. Without it your position in a tunnel is estimated as before.

- 2026-12-28 UTC — (source only, not built) In a tunnel without GPS your position now moves as on iPhone: at the speed Apple expects on that stretch instead of your last speed, and it waits at the end of the tunnel until GPS is back. Outside tunnels it no longer moves on by itself.

## small22-source-20261225 — 2026-12-25 15:53 UTC — source-only / unreleased

- Implements all22 audited small issues using Rust policies and existing Android/JNI/C++ wiring: destination and route preference handoff, bounded voice levels, scheduled ETA, picker selection and saved-trip resume; link restoration, query generation recovery and Look Around retry; transit refresh and Apple place ETA; wrapped map bounds; photo pan bounds and identity; updater retry deadlines, complete release notes, validated canonical artifacts and callback ownership.
- Host checks: Rust81/81; native golden126500 assertions/0failures, including walking/cycling preference fields in both request variants; Kotlin2.5 PSI17 files/0syntaxerrors; git diff --check passed. Android compilation, APK and UI acceptance have not run. Native map regressions remain outside this isolated source change.
- Commit/finalize deferred: the existing finalizer writes root-filesystem task state/logs and enables automatic local merge, conflicting with current storage restrictions and worktree isolation. No commit, merge or push is claimed.

- Satellite: real mountains. Tilt the map and the ground rises to its true height from Apple's own height tiles; nearer ridges hide what is behind them, and the camera, pins, routes and 3D city models stand on the same ground.
- Adds a transit tile reader (navcam::transit) and a transit_dump example; transit lines are read but not drawn yet.

- 2026-12-25 16:17 UTC — Source-only small22-source-20261225 administrative finalization supersedes the earlier helper blocker; preserves isolated feature branch and all22 audited fixes.
- 2026-12-25 17:15 — Keep outgoing tile styles stable while replacements fade in, preventing dark road-edge flashes during zoom transitions; native capture checks preserve the final map appearance.
- 2026-12-30 14:16 UTC — REBUILD_GUIDE.md: how the track shapes of public transport routes are packed; the note about the signing key is gone.
- 2026-12-29 16:18 UTC — Add REBUILD_GUIDE.md: instructions for building or porting the map, from the basics to small details: layers, data sources, tile formats, navigation and voice. Text only, no app change.
- 2026-12-30 13:54 UTC — REBUILD_GUIDE.md: new chapter on using the ready-made engine (which folders to copy, commands, other systems); Apple's own height profile, public transport routes and planned departures. Text only.
