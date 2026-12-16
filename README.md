# iOS Maps Core

Android map app with a C++/Vulkan engine that draws Apple's own map tiles (app id `com.iosmaps.core`).

- `core-app/` — the app (Kotlin + Compose UI, C++ engine in `core-app/app/src/main/cpp`).
- `renderer-core/` — shared Apple tile decoders the engine links (`dv3d`, `tmesh`, `bldg142`).

Every push to `main` builds the debug APK on GitHub Actions with the app's fixed signing key and publishes it as its own
release: download `iosmaps-core-debug.apk` from the latest release. Each build installs over the previous one.
What changed in each build is listed in `core-app/CHANGELOG.md` and in that build's release notes.
