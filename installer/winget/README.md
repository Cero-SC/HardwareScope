# Winget Packaging

Generate ready-to-submit `microsoft/winget-pkgs` manifests for a published HardwareScope release:

```powershell
./installer/winget/Generate-WingetManifests.ps1 `
    -Version 2.0.19 `
    -InstallerSha256 C8488801B6FEC0B0C2ECF21C06F31EEF65EC53FD3018FC942FDE08E2553C081C
```

This outputs the three required schema `1.9.0` manifests (`version`, `installer`, `defaultLocale`) under `installer/winget/out/`, which can be validated with `winget validate --manifest installer/winget/out` and submitted to `microsoft/winget-pkgs`.
