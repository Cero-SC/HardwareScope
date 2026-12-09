param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+$')]
    [string]$Version,

    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[A-Fa-f0-9]{64}$')]
    [string]$InstallerSha256,

    [string]$OutputDirectory = (Join-Path $PSScriptRoot "out")
)

$ErrorActionPreference = 'Stop'
$packageId = 'Cero-SC.HardwareScope'
$installerUrl = "https://github.com/Cero-SC/HardwareScope/releases/download/v$Version/HardwareScope-Setup-$Version-x64.exe"
$releaseNotesUrl = "https://github.com/Cero-SC/HardwareScope/releases/tag/v$Version"
$shaUpper = $InstallerSha256.ToUpperInvariant()

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$versionManifest = @"
# Created using Generate-WingetManifests.ps1
PackageIdentifier: $packageId
PackageVersion: $Version
DefaultLocale: en-US
ManifestType: version
ManifestVersion: 1.9.0
"@

$installerManifest = @"
# Created using Generate-WingetManifests.ps1
PackageIdentifier: $packageId
PackageVersion: $Version
InstallerLocale: en-US
InstallerType: inno
Scope: machine
UpgradeBehavior: install
Installers:
- Architecture: x64
  InstallerUrl: $installerUrl
  InstallerSha256: $shaUpper
ManifestType: installer
ManifestVersion: 1.9.0
"@

$localeManifest = @"
# Created using Generate-WingetManifests.ps1
PackageIdentifier: $packageId
PackageVersion: $Version
PackageLocale: en-US
Publisher: Cero-SC
PublisherUrl: https://github.com/Cero-SC
PublisherSupportUrl: https://github.com/Cero-SC/HardwareScope/issues
PrivacyUrl: https://github.com/Cero-SC/HardwareScope/blob/main/PRIVACY.md
PackageName: HardwareScope
PackageUrl: https://github.com/Cero-SC/HardwareScope
License: MIT
LicenseUrl: https://github.com/Cero-SC/HardwareScope/blob/main/LICENSE.txt
ShortDescription: Lightweight native C++ Windows hardware monitor with live sensors, OSD, and game FPS.
ReleaseNotesUrl: $releaseNotesUrl
Tags:
- hardware-monitoring
- sensors
- osd
- fps
- temperatures
ManifestType: defaultLocale
ManifestVersion: 1.9.0
"@

$utf8 = [Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText((Join-Path $OutputDirectory "$packageId.yaml"), $versionManifest, $utf8)
[IO.File]::WriteAllText((Join-Path $OutputDirectory "$packageId.installer.yaml"), $installerManifest, $utf8)
[IO.File]::WriteAllText((Join-Path $OutputDirectory "$packageId.locale.en-US.yaml"), $localeManifest, $utf8)

Write-Host "Generated winget manifests for $packageId $Version in $OutputDirectory"
