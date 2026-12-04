# HardwareScope 2.0.16 — reconciled development build

This revision preserves the September 23 local build's changes and adds NVIDIA
Blackwell GPU hotspot monitoring. It is not yet a qualified public stable release.

- Preserves per-frame telemetry, session recording, game profiles, and the newer
  settings, graph, overlay, and UI fixes from the installed 2.0.15 build.
- Adds read-only RTX 50-series hotspot monitoring through a pinned official
  PawnIO module, using the hottest valid thermal channel without substituting
  core or memory temperatures.
- Makes GPU Hot Spot temperature available in Graphics and normal OSD selection;
  uses the compact GPU Hotspot overlay label without changing existing selections.
- Adds decoder and OSD regressions plus an explicitly invoked live hardware probe.
- Includes module attribution and the corresponding official source archive.

Local verification: all three CTest suites passed; installer upgrade completed;
app/service/updater hashes matched the reconciled build; settings were unchanged
through installation; installed-service hotspot and visible sensor row verified.
See docs/QUALIFICATION_STATUS.md for evidence and outstanding release gates.

The stable update manifest remains unchanged until an exact-byte release candidate
passes the documented qualification and public-download verification process.
