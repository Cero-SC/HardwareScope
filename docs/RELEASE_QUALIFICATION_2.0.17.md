# HardwareScope 2.0.17 qualification

Source: `7ebb13c7273336e9941d3660c783947142b9e8f8`.
Installer SHA-256: `74a6d2869ba914dcb310068c1cd04e7b174783669ab4dca35b8a91087dc364f1`.

- [Tagged build and deterministic tests](https://github.com/Cero-SC/HardwareScope/actions/runs/47254515593) passed.
- [Historical upgrade and production UI](https://github.com/Cero-SC/HardwareScope/actions/runs/47254889751) passed using the actual 2.0.12 updater and exact candidate installer. Verified all three installed versions, settings preservation, and relaunch fixture; separately tested packaged main/settings UI.
- [Invalid runtime rejection](https://github.com/Cero-SC/HardwareScope/actions/runs/47254885933) passed. Setup returned exit 7 before changing any existing file or removing service registration; the prior service restarted after the intentionally damaged external DLL was restored. This is prevention of the observed failure, not arbitrary post-replacement or power-loss rollback.
- Exact GitHub package installed locally on Windows build 26200.9168 with unchanged settings and matching app/service/updater/PresentMon hashes.
- Passive FPS transport check: 23 fresh statistics publications, 94 frame intervals, final age 47 ms, zero transport loss. This does not establish independent FPS accuracy or CS2 performance.
- 302-second, 61-sample resource check: all three processes stayed responsive and retained PIDs; combined average total CPU 0.1662% on 32 logical processors. Combined private memory grew 1.25 MiB. App handles increased during startup, then settled at 355 throughout the final minute. This short check does not establish long-term leak freedom.
- Independent hardware-reference comparison explicitly skipped at the user's request. No independent temperature-accuracy claim is made. The evidence validator requires a separate explicit waiver for this skipped entry.

Machine-readable qualification and resource samples accompany the release assets.
