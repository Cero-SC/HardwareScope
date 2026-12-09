# HardwareScope 2.0.19

- Adds a native Intel CPU temperature provider via the official signed PawnIO `IntelMSR` module (`CPU Package`, `Core Max`, and per-core DTS readings with strict `CPUID` and `TjMax` validation).
- Adds configurable temperature threshold highlights (`Warn` and `Crit` °C) in both the main sensor table and the on-screen display.
- Adds a one-click **Export diagnostics** report under **Settings → General** that writes a sanitized Markdown summary asynchronously without blocking the UI thread.
- Organizes release notes under `docs/release-notes/`, adds `SECURITY.md` and Dependabot for GitHub Actions, and modularizes `NativeWindow` actions and deterministic feature tests.

No additional background polling threads are introduced. Existing settings are preserved. This release remains unsigned.
