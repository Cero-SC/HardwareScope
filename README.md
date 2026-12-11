<p align="center">
  <img src="assets/hardwarescope-windows-icon-master.png" alt="HardwareScope logo" width="160">
</p>

# HardwareScope

[![Windows CI](https://github.com/Cero-SC/HardwareScope/actions/workflows/ci.yml/badge.svg)](https://github.com/Cero-SC/HardwareScope/actions/workflows/ci.yml)
[![Latest release](https://img.shields.io/github/v/release/Cero-SC/HardwareScope)](https://github.com/Cero-SC/HardwareScope/releases/latest)

Watch CPU and GPU temperatures, frame times, and 1% lows while you play.
Choose which sensors appear on screen, move FPS to its own corner, or keep
HardwareScope in the tray and open a graph when you need it.

[![Download HardwareScope for Windows x64](https://img.shields.io/badge/Download_for_Windows-x64-22c7bd?style=for-the-badge&logo=windows)](https://github.com/Cero-SC/HardwareScope/releases/download/v2.0.20/HardwareScope-Setup-2.0.20-x64.exe)

[Release notes, portable ZIP and checksums](https://github.com/Cero-SC/HardwareScope/releases/latest) · [Hardware support](docs/SUPPORT_MATRIX.md) · [Report a bug](https://github.com/Cero-SC/HardwareScope/issues/new/choose) · [Roadmap](ROADMAP.md)

**Windows 10 or 11, x64.** Setup needs administrator approval for the sensor
service and bundled PawnIO prerequisite. The installer is unsigned, so Windows
may show an unknown-publisher warning. See [signing policy](CODE_SIGNING_POLICY.md)
and [privacy](PRIVACY.md).

Already installed? Open **Settings → Check for updates**. Choose **Update now**
or set a reminder. Your preferences carry over.

![Illustrated preview of a horizontal overlay, Favorites and frame-time history with example readings](assets/monitor-preview.svg)

*Illustration with sample readings. Available sensors depend on your hardware.*

## First run

1. Choose recommended monitoring or pick your own sensors during setup.
2. Star a sensor to keep it in **Favorites**. Check **OSD** to show it in the overlay.
3. Start a supported game to see FPS. Allow time for 1% lows to collect frames.

## Highlights

- CPU, GPU, storage, memory, motherboard, fan, power, voltage, usage, and clock
  telemetry when supported by the installed hardware
- Searchable sensor table organized into collapsible sections
- Dark, Midnight and light themes with configurable accent/text colors
- Compact OSD with corner placement, vertical or horizontal layout, spacing,
  opacity, and scaling controls
- A simple Favorites view with one-click stars and automatic CPU/GPU temperature defaults
- Portable settings import and export with format validation
- A lightweight first-run setup with recommended or customizable configuration
- Standard, large, and extra-large interface text plus an optional high-contrast palette
- Keyboard sensor workflow: arrow keys navigate, `F` toggles a Favorite, Space
  toggles OSD membership, `Ctrl+F` searches with normal editing/paste, and
  `Ctrl+,` opens Settings
- Optional global `Ctrl+Shift+O` overlay shortcut, with shortcut-conflict reporting
- Independent, game-only FPS capture and display settings
- Rolling 1% low FPS targeting a 60-second window, calculated from the slowest
  eligible PresentMon frame intervals, with explicit sample-count/five-second
  warm-up gates and honest achieved-coverage reporting when capacity is shorter
- RTSS-style per-frame OSD frametime graph with hitch-preserving min/max
  downsampling and honest waiting, stale, capture-gap, and capacity states
- Optional target-FPS frame-budget guides in both frametime graph surfaces,
  including explicit above/below-scale labels instead of clamped positions
- Explicit FPS states for game discovery, capture warm-up, live capture, and 1% low warm-up
- HWiNFO-style live graphs in the OSD or a detachable resizable window, with up
  to four same-unit sensor lines, fixed/adaptive/custom scales, grid and value
  labels, 5-second to 5-minute history, independent refresh, colors, thickness,
  pause/reset, zoom, and saved window placement
- A grouped Gaming setup showing the selected game, active preset, capture and
  recording state, plus persistent per-game overlay/target-FPS presets
- Opt-in, local CSV session recordings, bounded to 15 minutes or 64 MB and
  written on a background thread under Documents\HardwareScope Sessions; an
  optional versioned per-frame sidecar records hitch/replay context and loss
- Minimize-to-tray behavior, startup options, and single-instance enforcement
- Verified GitHub updates with installer size and SHA-256 validation
- Statically linked MSVC runtime; no separate Visual C++ redistributable needed

## Sensor access and safety

HardwareScope reads telemetry only. It does not change voltages, fan curves,
clock speeds, memory timings, or power limits. Its Windows service performs the
small amount of privileged read-only sensor access that cannot be done from the
normal desktop process.

Unsupported or ambiguous readings are omitted instead of being guessed. Sensor
coverage depends on the CPU, GPU, motherboard controller, DIMMs, storage
firmware, and available vendor interfaces.

## Requirements

- Windows 10 or Windows 11
- 64-bit processor
- Administrator approval during installation

Setup includes the official PawnIO 2.2.0 installer for supported CPU,
motherboard and DDR5 temperature access. It checks existing installations and
does not remove the shared driver when HardwareScope is uninstalled.
Some hardware remains unsupported; installing the driver does not add sensor
support for every CPU or motherboard.
See the [native support and qualification matrix](docs/SUPPORT_MATRIX.md) for
implemented boundaries, game/OSD limitations, and areas still needing validation.

The portable ZIP includes PawnIO Setup under `prerequisites/`. It requires
manual prerequisite installation and elevation for direct privileged sensors;
the full installer is recommended for service-backed monitoring and FPS.

## Build from source

HardwareScope uses C++23, Win32, Direct2D and DirectWrite.

Prerequisites:

- Visual Studio 2022 or newer with Desktop development with C++
- CMake 3.28 or newer
- Inno Setup 6 to create the installer

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
ctest --preset windows-x64-release
```

The production application is written to
`out/build/x64-release/Release/HardwareScopeNative.exe`. The project also builds
separate test/probe executables; test-only window hooks are not compiled into
the packaged application.

## Project layout

- `src/` and `include/` — application, OSD, sensor providers, updater, and service
- `resources/` — application assets and embedded read-only PawnIO modules
- `installer/` — Inno Setup template
- `tests/` — deterministic core, UI, updater, hardware, and soak probes
- `docs/` — architecture, performance budgets, and second-PC validation
- `third_party/` — pinned runtime dependencies included with attribution

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for dependency and license
details, [PRIVACY.md](PRIVACY.md) for network behavior, and
[RELEASING.md](RELEASING.md) for the verified release process.

## License

HardwareScope is released under the terms in [LICENSE.txt](LICENSE.txt).
