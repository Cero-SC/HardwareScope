# HardwareScope 2.0.22

Updates work as before. Installers remain unsigned, and the updater’s new
Authenticode publisher check is off by default. If a build enables the check
and it blocks an update, the error message explains that HardwareScope could
not verify the installer signature or publisher.

Use **Settings → Check for updates** or download and run the installer.

## Publisher verification

- With the check enabled, an empty publisher pin blocks all in-app installs.
- New tests cover signature verification and publisher matching.
- [RELEASING.md](../../RELEASING.md#signing-gate) explains how to set the
  publisher pin and enable the check once SignPath signing is live.
