# Third-party notices

## JSON for Modern C++ 3.12.0

- Project: https://github.com/nlohmann/json/tree/v3.12.0
- Unmodified single header: `third_party/nlohmann/json.hpp`.
- SHA-256: `AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63`.
- MIT License, copyright 2013-2025 Niels Lohmann.
- Full license: `third_party/nlohmann/LICENSE.MIT`, distributed as `nlohmann-json-LICENSE.txt`.
- Used only to parse update manifests; no runtime DLL dependency.

HardwareScope 2.0's sensor implementations are informed by these audited upstream projects and pinned revisions.

## LibreHardwareMonitor 0.9.6

- Project: https://github.com/LibreHardwareMonitor/LibreHardwareMonitor
- Revision: `3d331e3370efb858411f19511373eff65a218701`
- License: Mozilla Public License 2.0
- Used for verified AMD ADL, AMD Family 17h, and Nuvoton register/structure definitions.

## RAMSPDToolkit

- Project: https://github.com/Blacktempel/RAMSPDToolkit
- Revision: `3b47b960e0830fef344624ad5e389675d5f0a1ce`
- License: Mozilla Public License 2.0
- Used for verified PawnIO PIIX4 SMBus protocol and DDR5 temperature-register interpretation.
- Embedded `SmbusPIIX4.bin` SHA-256: `3CAAB1F324C402D8C22E6E82CE98A363092262EDF38E2CE32A8B60F01C1E3703`

HardwareScope's DIMM provider is intentionally read-only. It does not use the upstream SPD page-write paths and does not expose thermal warning or critical-limit registers as live temperatures.

## PawnIO modules

### NVIDIA Blackwell hotspot reader

- Unmodified signed `resources/Nvidia.bin` from LibreHardwareMonitor revision `9e2d677cefff5c614ecc38da88fbc447eb478e2a`, path `LibreHardwareMonitorLib/Resources/PawnIo/Nvidia.bin`.
- SHA-256: `2A51262B7215BF3EA82C0F507BC4AF50243141F82542DFE611A885C71CE2629A`.
- Module copyright: 2026 CapFrameX, Blacktempel; LGPL-2.1-or-later.
- Module source reference: https://github.com/namazso/PawnIO.Modules/blob/34fb98184f3f7df456f1a6310d6374bda4261737/Nvidia.p
- Only `ioctl_read_thermal_registers` is used. Six validity-tagged fixed-point channels are reduced to their maximum; unsupported/failed responses produce no sensor. No memory-temperature or write controls are invoked.
- Integration contract cross-checked against LibreHardwareMonitor's `PawnIo/Nvidia.cs` at the revision above (MPL-2.0).
- Binary provenance verified against the official PawnIO.Modules 0.2.12 release: its `Nvidia.bin` has the identical SHA-256 above.
- Corresponding complete upstream source archive: `third_party/pawnio/PawnIO.Modules-0.2.12-source.tar.gz`, obtained from https://api.github.com/repos/namazso/PawnIO.Modules/tarball/0.2.12.
- Source archive SHA-256: `8F84923578D6E4C4DEEF6CA311C7819C1D71B4BA7609F49BBC49D5C31062D21B`. The upstream license and build sources are retained in that archive.

### Intel CPU MSR thermal reader

- Unmodified signed `resources/IntelMSR.bin` from the official PawnIO.Modules 0.2.12 release (`release_0_2_12.zip`), matching `IntelMSR.p` inside `third_party/pawnio/PawnIO.Modules-0.2.12-source.tar.gz`.
- SHA-256: `30A5A302283DE1E080DFEE99E686ECA91D7E53E911095CB91A320FB961F1CE12`.
- Module copyright: 2025 namazso; LGPL-2.1-or-later.
- Only `ioctl_read_msr` is used on thermal read registers (`MSR_IA32_TEMPERATURE_TARGET`, `MSR_IA32_PACKAGE_THERM_STATUS`, `MSR_IA32_THERM_STATUS`). `ioctl_write_msr` is never invoked.

The full license text accompanying the embedded PawnIO modules is retained in `resources/PawnIO-Modules-COPYING.txt`.
It is also included in installed and portable packages as `PawnIO-Modules-COPYING.txt`.

## PawnIO official installer 2.2.0

- Unmodified official signed binary from https://github.com/namazso/PawnIO.Setup/releases/tag/2.2.0
- SHA-256: `1F519A22E47187F70A1379A48CA604981C4FCF694F4E65B734AAA74A9FBA3032`
- Official binary edition is proprietary; installer redistribution is permitted by
  https://github.com/namazso/PawnIO.Modules/wiki/Using-PawnIO-Modules .
- The official installer retains its own terms and installs the shared runtime.
  HardwareScope's license does not relicense that runtime.

## PresentMon 2.4.1

- Project: https://github.com/GameTechDev/PresentMon
- SHA-256 (`third_party/presentmon/PresentMon-2.4.1-x64.exe`): `D74183E7AE630F72CD3690BE0373ECBFDC6CBB86578148AAB8FA2A7166068F34`
- License: MIT
- The official x64 console runtime is packaged as HardwareScope's privileged,
  game-only frame-event analysis backend. HardwareScope consumes only its
  real-time CSV stream and starts it only while a detected game is running.

Copyright (C) 2017-2024 Intel Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom
the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES
OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
OR OTHER DEALINGS IN THE SOFTWARE.
