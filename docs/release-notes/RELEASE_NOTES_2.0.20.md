# HardwareScope 2.0.20

- Bypasses WinHTTP and CDN caches (`WINHTTP_FLAG_REFRESH`, `Cache-Control: no-cache`, and a timestamp query parameter) on manual **Check for updates** clicks so newly published releases appear immediately.
- Expands Nuvoton Super I/O detection to support `NCT6798D`, `NCT6797D`, and `NCT6796D` alongside `NCT6687D` and `NCT6799D`.
- Adds a `winget` manifest generator under `installer/winget/` for `microsoft/winget-pkgs` submissions.
- Splits the frame telemetry test suite into `tests/frame_telemetry_tests.cpp` and adds deterministic tests for manual update cache-busting and Nuvoton Super I/O identification.

No additional background polling threads are introduced. Existing settings are preserved. This release remains unsigned.
