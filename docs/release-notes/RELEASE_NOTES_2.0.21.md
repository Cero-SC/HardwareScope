# HardwareScope 2.0.21

HardwareScope now checks that the GitHub release tag and installer filename
both match the version shown in the update feed. A mismatch stops the update
before download. Existing settings and the pre-rename GitHub links remain supported.

Use **Settings → Check for updates** to upgrade. The installer remains unsigned.

## Release checks

- The build verifies the bundled PresentMon binary against its pinned SHA-256.
- Candidate tests cover the current stable updater, the older 2.0.12 updater,
  packaged main and settings windows, and failed sensor prerequisite checks.
