# Qualification progress - September 6-16, 2026

This is a scoped evidence record, not stable-release approval. The runtime
fixes below are **not in the v2.0.14 draft installer**. A locally built 2.0.15
app, service and updater containing the FPS-delivery fix were installed on the
developer's PC on September 6. On September 15 the current tested Release app,
service and updater binaries were installed in place locally, including the
keepalive follow-up and PresentMon restart throttle fix. These local installations
and the isolated capture test do not qualify a release: a tagged candidate's
exact bytes and production pipeline must be requalified before promotion.

On September 17, the post-Opus-audit Release app, service and updater were
installed in place locally after the verification recorded below. The automatic
sensor service and desktop app restarted successfully, installed hashes matched
the tested outputs exactly, and the settings SHA-256 remained
`A3388274FFBE23EE13C195E659DD6FF5178459160226927D304DFAFD253F21C1`.
The previous binaries were retained in the ignored local output backup. This
was an in-place developer refresh, not tagged-installer qualification.

## Implemented and locally checked

### September 22 source candidate and scoped runtime follow-up

- The frame channel is versioned as `FrameSamples.v2` and carries a producer
  heartbeat/instance plus per-frame process identity. Read-only clients reconnect
  a stale retained mapping, generation changes rebase cursors without unsigned
  loss underflow, and exact double-stamped statistic endpoints prevent a metric
  from being attributed to an earlier ring record.
- The local frametime history is bounded at 131,072 points and reports requested
  versus retained coverage. Producer restarts preserve same-game history with a
  visible line break; confirmed game changes reject mixed old-game records.
  Unavailable selected FPS fields remain visible and distinguish warm-up from
  stopped, stale, or disconnected capture.
- Target-FPS frame-budget guides and optional bounded per-frame recording are
  implemented. The recording sidecars include timebase, producer/game identity,
  exact evaluation endpoints, algorithm parameters, continuity/loss, replay-ready
  semantics, and distinct duration/byte stop reasons. Sensor CSV remains compatible.
- Release app, service, core tests, UI smoke and worker-probe targets compile.
  Core, UpdaterRecovery and ReleaseEvidence pass (3/3). Deterministic coverage
  includes producer restart, loss-only batches, mixed-game drains, 99/100/101
  1% tail boundaries, five-minute high-FPS retention, successive recordings,
  and duration/aggregate-byte caps.
- Installed v2 transport and production UI boundaries now have the scoped local
  evidence below. Exact tagged-package qualification, controlled resource work,
  and extended real-game accuracy remain pending. Do not infer them from the
  deterministic source tests. The earlier 15-second installed
  baseline (app 2.81% of one core/55.3 MiB, service 0.00%/10.7 MiB, PresentMon
  0.00%/12.2 MiB, no handle growth) did not establish a capture target and is not
  a game benchmark.

#### September 22 reviewed local installation

- The reviewed install helper reported matching installed hashes and an unchanged
  settings file. The desktop app restarted as PID 8464 and the sensor service was
  running with automatic start. Recovery artifacts are retained at
  `out/install-backup-20260922-203850`; the result is recorded in
  `out/install-20260922-reviewed-result.txt`. After all checks, the settings
  SHA-256 remained
  `FFA2A15AE44B17CE7EED10DB74DA137041EED0DB8E93D788861D60FFC6D4BEB7`.
- The installed production UI boundary passed against app PID 8464: the app and
  Settings exposed no internal test hooks. The first unelevated probe could not
  open the elevated Settings window; rerunning the same probe at matching
  elevation passed. Evidence is retained at
  `out/installed-ui-boundary-20260922.txt`.
- The first read-only v2 probe attached to an already-running user game (`WowB`,
  PID 34728), not the short-lived fixture. It observed FPS 30, producer instance
  13779470644989596957, 39 fresh per-frame intervals, and zero transport loss.
  The fixture exited naturally and the user's game was not stopped or changed.
- That run's cadence verdict is invalid: the probe counted
  `SensorSnapshot.captured_qpc`, but `SensorBridgeClient::Collect` intentionally
  appends sensor rows without copying that field. The probe now measures distinct
  frame-statistics evaluation QPC publications, expects the service's roughly
  50 ms active-target cadence, and requires fresh final statistics/presentation
  state.
- The corrected passive probe passed against the existing `WowB` process: 23
  fresh frame-statistics publications, FPS 59, producer instance
  13779470644989596957, final statistics age 77 ms, 76 fresh frame intervals,
  and zero transport loss.
- The service was then restarted with `Restart-Service` while the app and game
  remained running. The app stayed PID 8464; the automatic/running service became
  PID 38104. A post-restart passive probe passed with 24 publications, FPS 54,
  new producer instance 15418645017610948988, final statistics age 15 ms, 65
  fresh intervals, and zero transport loss. This establishes fresh publication
  from a new service generation without stopping the selected game; it is not a
  long-run continuity or FPS/1% accuracy comparison.
- A limited 15-second snapshot before the service restart measured the app at
  4.27% of one CPU core, 75.6 MiB and zero handle growth; the service at 0.00%,
  10.5 MiB and a one-handle increase; and PresentMon at 0.00%, 12.1 MiB and zero
  handle growth. The production UI boundary check ran nearby, so this is not a
  controlled idle/game benchmark or a long-run leak result.

#### September 23 four-audit-fix implementation and local qualification

- The four confirmed September 22 audit findings are fixed in source. PresentMon
  snapshot tick/QPC clocks are captured under the frame-writer mutex, preventing
  unsigned freshness underflow and making the published evaluation endpoint no
  earlier than its included frame. Reported transport loss is reconciled with
  later holes within and across batches without double-counting or masking an
  unrelated future gap. A paused floating graph now explicitly resumes only when
  its source crosses between ordinary sensor history and per-frame history, so
  live frametime is not labeled frozen; cosmetic settings preserve pause.
- Deterministic regressions cover the lock/clock ordering, genuinely stale data,
  coherent and monotonic evaluation endpoints, cached-low endpoint independence,
  later and multiple within-batch holes, loss-only and batch-tail credit, credit
  expiry, and exact visual continuity breaks. The full warnings-as-errors Release
  build completed and Core, UpdaterRecovery and ReleaseEvidence passed (3/3).
  Isolated instrumented UI smoke also passed the Settings-style and preset-style
  graph transitions. Hover timing alone was skipped because of physical pointer
  activity; observed paint p95 was 1.201 ms, GDI handles were 47 to 48, and USER
  handles were 23 to 23.
- The verified local install helper reported `PASS`; evidence is retained in
  `out/install-20260923-audit-fixes-result.txt`, with the previous local bytes in
  `out/install-backup-20260923-123614`. The app restarted as PID 7024 and the
  service was running with automatic start. Installed SHA-256 values were app
  `7D40077F26F8652348E1E60071C2A0302AA0D7FCE04C1A50B4A9E69B51DDDC65`,
  service `2C38EF208055689C81D69C6E71FD0491CAC472FEE28780F3484AA9A088F85979`,
  and updater `8480E2A328506BB6D10243B6ADC48977464C459D8B9B90E0E723158843DF872C`.
  The settings SHA-256 remained
  `FFA2A15AE44B17CE7EED10DB74DA137041EED0DB8E93D788861D60FFC6D4BEB7`.
- The elevated production boundary probe passed against PID 7024, including the
  new message boundary: neither the packaged app nor Settings exposed internal
  test hooks. A passive probe against the already-running `WowB` process (PID
  31420) then passed with 23 fresh statistics publications, FPS 127, 145 fresh
  frame intervals, zero loss, final statistics age 61 ms, and producer instance
  12365512059534287181. It did not stop or modify the game.
- This was a scoped local implementation/test/install follow-up, not a new Claude
  re-audit, tagged-package qualification, long-run continuity/resource run, or
  real-game FPS/1% accuracy comparison. The remaining qualification items below
  stay open.

- Graph history advances when the producer stops delivering snapshots. Stale
  series become unavailable and old points expire without invented samples.
  Explicit pause freezes history; recovery has a gap. Visible graph surfaces
  use a one-second aging timer; hidden OSD surfaces stop that timer. This does
  not establish freshness behavior for every non-graph sensor label.
- FPS discovery stays responsive at slow hardware polling settings: while FPS
  is enabled but unavailable, snapshot publication is capped at 500 ms. Full
  hardware collection remains on its own configured deadline. This adds at
  most two discovery publications per second; aggregate cost is not yet measured.
- FPS freshness uses the actual presentation QPC timestamp. Buffered rows over
  2.5 seconds old, future timestamps and malformed timestamps are rejected.
  Selected-stream stale gaps reset statistics on fresh recovery; stale foreign
  streams do not. Raw QPC orders frames, avoiding coarse clock rounding errors.
  Real long presentation intervals up to the 60-second history are retained.
- Production and instrumented targets build. All three CTest suites pass:
  Core, UpdaterRecovery and ReleaseEvidence. These include outage, polling and
  timestamp regressions. UpdaterRecovery covers failed handoff/relaunch, **not
  failure after installer file replacement**.
- Isolated synthetic UI smoke passes. Observed paint p95 was 1.048 ms; GDI
  handles stayed 47 to 47 and USER handles 25 to 25. This is not a production
  game-capture benchmark or an exact-byte packaged soak test.

## Exact-byte historical installer upgrade

[Hosted Windows run 34057470013](https://github.com/Cero-SC/HardwareScope/actions/runs/34057470013)
passed clean 2.0.12 installation, upgrade to 2.0.14, runtime access, automatic
running service, installed app/service/updater version checks, preservation of
seeded user settings and uninstall while preserving shared PawnIO.

| Installer | SHA-256 |
|---|---|
| 2.0.12 baseline | A3B3C0E13C84C35590C69C9416E5D7A3171AA5BE07A4E7C8F235A3FEF0FDD5C9 |
| 2.0.14 draft | EA098084F5C73B7B3C5C6D81D3A78EFF392B14B58860FE76311B278A3CDA138C |

Candidate bytes came from the successful tagged build artifact and matched the
separately verified draft installer. The workflow has read-only permissions;
it neither rebuilds the installer nor publishes a release. Package tests refuse
to run outside a clean disposable GitHub-hosted Windows runner.

[Follow-up run 34058199398](https://github.com/Cero-SC/HardwareScope/actions/runs/34058199398)
repeated those checks on the same installer bytes and passed the external
production UI boundary probe: the packaged main window and Settings expose no
internal test messages, and Settings opens and closes. The probe was built from
`a39478e`; the application under test was the unchanged v2.0.14 installer.
This closes that narrow hook-boundary gate for 2.0.14, not full visual QA.

## Bundled PresentMon output contract

Offline replay of the official
[v2.4.1 test_case_2.etl](https://github.com/GameTechDev/PresentMon/blob/v2.4.1/Tests/Gold/test_case_2.etl)
through the bundled 2.4.1 executable produced 204 rows, including 104 positive
presentation intervals, with the required production CSV fields. The fixture
contains Presenter.exe and dwm.exe, **not CS2**. Its SHA-256 is
`71194538CF20CCE3ADA1FEBCE98DD12E978920DB00ADEE7FDD1AF2886983FAF3`.

After downloading that pinned upstream fixture into an ignored output directory:

```powershell
./tests/validate_presentmon_replay.ps1 -TracePath ./out/qualification/presentmon-v2.4.1-test-case-2.etl -OutputDirectory ./out/qualification/verified-replay
```

The script verifies the trace hash, uses offline `--etl_file` mode with the
production metric flags and raw `--qpc_time`, bounds execution to 30 seconds,
and retains CSV/stderr. It never starts or stops a live ETW session. This checks
the actual binary's output format; synthetic C++ tests separately exercise
parser freshness. It is not an end-to-end live-game parser accuracy test.

The upstream [CSV implementation](https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.4.1/PresentMon/CsvOutput.cpp)
and [metrics implementation](https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.4.1/PresentMon/OutputThread.cpp)
establish that `TimeInQPC` represents presentation start. `CPUStartQPC` is not
used for freshness because CPU work for a genuine long frame can start earlier.

## Remaining qualification

### Live CS2 follow-up: issue found, not fully passed

The September 6 22:36 local-time isolated 90-second run used the latest
capture/parser/statistics and OSD renderer in `HardwareScopeLiveFpsOsdProbe`.
The installed app and sensor service were stopped. The probe uses a private
ETW session and is not packaged; service IPC/worker scheduling were bypassed.
CS2 was visually confirmed at its main menu, with the temporary FPS and 1% low
overlay visible and no installed monitoring overlay. No game settings changed.

- 824 samples; FPS available in 795, lows in 755; zero OSD text/value mismatches.
- First FPS at 2.187 seconds; first 1% low at 4.359 seconds. Low warm-up is
  intentional until at least 100 accepted intervals exist.
- Nine unavailable samples after startup, in three brief episodes around
  9.7, 28.1 and 71.6 seconds. Raw events continued: maximum presentation gap
  was 83.229 ms. Thus these were not multi-second rendering pauses in CS2.
- Latest frame-time values changed about once per second (mean 1008 ms,
  observed 907-1109 ms), despite roughly 100 ms probe snapshot polling.
- Final smoothed FPS independently recalculated to 136, matching the probe.
  Final displayed low was 45; raw 60-second-history calculation gave 39.
  History resets after freshness gaps mean these populations differ; this is
  not yet evidence of an arithmetic error. Delivery/freshness interaction needs
  investigation before declaring low statistics reliable through those gaps.
- Probe and its PresentMon child exited; empty OSD cleared. Installed monitoring
  was left stopped at the user's request. CS2 remained running.

The original probe printed a component-path PASS because it checked availability
counts, output formatting and cleanup, not continuity. Manual evidence review
overrides that as a **full FPS qualification failure**. The harness now counts
post-start unavailability as failure for continuous-render tests; raw-event
analysis remains necessary to distinguish actual game pauses. No shipping FPS
behavior was changed to conceal these findings.

Local evidence: `out/qualification/cs2-isolated-20260906-223622/`.
Readings SHA-256: `E35A6B7890CC167F34FCE95ED6214DB4BF1F0B8D5FB97B4AC09E840B147B9DA2`.
Raw CSV SHA-256: `3902334023BF11342A6A81C5A6884E66904288A075E6F372E64FFD5CC09A4E84`.

### Delivery correction and repeat test: passed within scope

The subsequent 22:43 isolated CS2 run fixed the delivery problem without
weakening the 2.5-second stale-frame guard or substituting receipt time for
presentation time. `SetTarget`, already called by the service's collection
loop, now flushes its configured named live ETW session at most once per 100 ms.
The fixed production name assumes a sole service instance; name-based ETW
control does not independently establish which process owns a colliding name.
There is no additional worker thread; failed non-startup flush requests back off to
five seconds. No flush occurs with FPS disabled or a stopped child process.

Why: the bundled [PresentMon output code](https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.4.1/PresentMon/CsvOutput.cpp)
already flushes stdout per row; its [trace configuration](https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.4.1/PresentData/PresentMonTraceSession.cpp)
does not request subsecond buffer delivery. The correction uses Microsoft's
documented [session flush operation](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/nf-evntrace-controltracew).
The measured latency improvement supports trace buffering as the cause of the
observed freshness failures; the PresentMon executable itself is unchanged.

- 90 seconds, 4,076 valid raw presentation intervals, 821 available FPS samples.
- Zero post-start dropouts and zero OSD text/value mismatches.
- All 821 smoothed FPS comparisons and 81 distinct cached low calculations
  matched independent raw-frame calculations using recorded QPC boundaries and
  actual low-history counts. The once-per-second low cache is respected.
- Average new-frame update spacing 114.47 ms (previously 1007.54 ms); maximum
  235 ms. Average event age 245.41 ms; maximum 546.69 ms.
- First available FPS at 422 ms rather than 2187 ms in the failing run.
- Probe stopped cleanly, cleared its OSD and left no PresentMon child running.
- The installed service remained stopped. This was CS2 menu/background rendering,
  not a played match, full service IPC integration or aggregate resource benchmark.

Evidence: `out/qualification/cs2-flush-20260906-224358/`. The repeatable validator is
`tests/validate_live_fps_capture.ps1` (PowerShell 7); when analyzing on another host,
pass the capture host's QPC frequency with `-QpcFrequency` (10,000,000 here).
The probe records the presentation/low-cache boundaries, not just rounded text,
so comparisons do not accidentally mix different rolling windows.

### September 15 review follow-up and local refresh

- The service's existing collection-thread keepalive now uses a testable flush
  controller. Core tests exercise its supplied session argument, no request with
  FPS disabled/a changed target/a dead child, 100 ms success and missing-session
  retries, five-second ordinary-error backoff, post-call deadlines and reset on
  replacement. They do not independently prove the production session constant
  or `SetTarget` integration, and do not substitute for a live ETW failure/recovery
  test.
- A pre-existing same-target child restart bug found in the September 15 Opus
  audit is fixed in source: the two-second start throttle stays armed after
  successful process creation, so a quickly exiting PresentMon child cannot be
  relaunched on every 50 ms service collection cycle. Core tests cover the
  deadline, repeated quick exits, live children, target changes and capture
  disable. The fix is in the September 15 local service refresh; a live
  repeated-exit failure test remains open.
- The older manual `HardwareScopeNativePresentMonRunnerProbe` now compiles its
  runner source with the same isolated-session option as the live OSD probe.
  Neither probe is packaged or registered as a CTest.
- A fresh Release build of the native tests, production service/updater and both
  manual probes succeeded with warnings as errors. Core, UpdaterRecovery and
  ReleaseEvidence CTests passed (3/3). The app, service, updater and native tests
  were rebuilt and all three CTests passed again immediately before the local
  refresh.
- An elevated in-place local refresh closed the desktop app through its main
  window, stopped the existing service, replaced only the app/service/updater
  binaries, then restarted the automatic service and desktop app. Installed
  SHA-256 hashes matched the tested Release outputs; the settings SHA-256 was
  unchanged after app restart. Byte-identical backups of the previous binaries
  and settings were retained outside source. PresentMon, PawnIO, shortcuts,
  installer registration and public releases were not changed. This is not an
  installer qualification run; installed version remains 2.0.15.
- Before that refresh, read-only inspection found the previously installed app,
  service and updater at 2.0.15, with the service running and automatic. The
  settings file differs from the September 6 pre-upgrade backup after intervening
  time. The byte-for-byte preservation check immediately after installation
  remains the relevant upgrade evidence, not today's settings comparison.
- A 15-second read-only snapshot of that pre-refresh desktop state measured app
  CPU at 1.56% of one core, service and PresentMon CPU below the sampling
  resolution, and handle changes of 0/+1/0 respectively. Capture target and
  game state were not established. This is not the new-build idle/tray/game
  resource qualification or a measurement of active 10 Hz flush cost.

### September 16 product-workflow implementation

- The main window now reports FPS discovery, frame warm-up, live capture and 1%
  low warm-up states using worker-owned status rather than inferred telemetry.
- Sensor rows and the floating graph have keyboard workflows; search supports
  caret movement, selection, deletion and clipboard paste. The UI follows the
  Windows high-contrast flag and protects primary numeric/legend text from
  low-contrast custom colors.
- Graph configuration explains same-unit and four-line rejections and preserves
  configured sensor identities while temporarily unavailable.
- The optional Ctrl+Shift+O overlay hotkey reports registration conflicts. The
  first-run flow describes detected availability and a concrete first workflow.
- Per-game overlay presets are bounded to 16 validated fixed-width records and
  saved on a latest-value background writer. Session CSV capture uses an
  eight-slot preallocated ring, a background writer, and 15-minute/64-MB limits;
  recorder backpressure drops recorder snapshots instead of blocking monitoring.
- A Claude Opus lead-software-developer audit returned `CHANGES_NEEDED`. Its
  valid findings were remediated: asynchronous recorder failures are surfaced,
  write/flush failures terminate capture, pending recorder rows drain on ordinary
  stop and shutdown, failure latches cannot mask each other, system-contrast
  palettes are cached, first-run hotkey copy is registration-aware, and overlay
  text has a black keyline for unknown backgrounds. Game discovery now remains
  active when FPS capture is disabled so presets can still apply. PresentMon
  lifecycle and synchronous ETW control moved off the hardware collection loop
  to a dedicated control thread.
- After those audit corrections, a warnings-as-errors Release build completed.
  Core, UpdaterRecovery and
  ReleaseEvidence CTests passed (3/3). The interactive native UI smoke suite and
  update-while-settings-modal smoke test also passed; UI paint p95 was 0.882 ms
  and repeated Settings GDI/USER counts remained 47/47 and 25/25. Core tests cover readable
  text-color fallback, profile capture/update/remove/persistence, and escaped CSV
  output. These checks do not replace Narrator, real-game, shortcut-conflict,
  slow-disk, installer or resource qualification.

### September 23 frame-telemetry audit remediation

- The five confirmed post-fix audit findings were corrected. Same-producer
  frame-channel reconnects retain their service cursor, report genuine ring
  overwrite loss, and do not replay already-consumed rows; a new producer still
  rebases the cursor and invalidates cached statistics. The app-side ring also
  rejects duplicate service sequences defensively.
- Reported transport loss is counted immediately but no longer creates an early
  speculative graph break. Breaks are placed on the exact following service
  sequence holes, including batch-tail, loss-only and multiple-hole cases.
- Sensor source, history-duration and graph-refresh changes now report history
  invalidation and resume a paused graph, while cosmetic changes retain the
  frozen snapshot. The common apply path covers both Settings and game presets.
- Recorder failures remain latched until `TakeFailure()` consumes them, including
  when another recording starts before the UI timer acknowledges the failure.
  Statistics seqlock contention uses a bounded same-producer last-good snapshot;
  expired or cross-producer data is never reported as fresh.
- Warnings-as-errors Release builds passed for the core tests, production app,
  instrumented app and UI smoke executable. The core suite passed three
  consecutive runs. Its deterministic coverage uses an isolated named mapping
  for reconnect identity, heartbeat recovery, invalid records, ring overwrite,
  producer restart and statistics contention; it also checks exact graph break
  indices, exact 28-column recorder rows, replay continuity and pending-failure
  consumption.
- A final independent Release `ALL_BUILD` completed successfully. CTest passed
  3/3: Core in 1.14 seconds, UpdaterRecovery in 0.25 seconds and ReleaseEvidence
  in 0.92 seconds. `git diff --check` was clean apart from the existing
  `CMakeLists.txt` LF-to-CRLF notice.
- An isolated instrumented UI smoke run used a unique test settings file and
  passed Settings/preset source, history and refresh invalidation routes plus
  both sensor/frametime direction changes. Paint p95 was 1.958 ms; repeated Settings
  resource counts remained GDI 47 to 47 and USER 23 to 23. The test-owned process
  was terminated after the suite. No installed app, service, game, production
  settings or ETW session was started, stopped or changed.
- No installation was performed. The already-running installed app remained PID
  4280 with SHA-256 `7D40077F26F8652348E1E60071C2A0302AA0D7FCE04C1A50B4A9E69B51DDDC65`;
  the production settings SHA-256 remained
  `FFA2A15AE44B17CE7EED10DB74DA137041EED0DB8E93D788861D60FFC6D4BEB7`.

### Other open checks

- Real-game capture (including CS2), swap-chain transitions, stalls and FPS/1%
  low agreement against recorded intervals; live ETW permissions and recovery.
- Long-running service/app/game continuity, repeated producer recovery, and
  controlled idle/tray/game CPU, memory and handle measurements.
- Slow-storage recorder backpressure, frame-sidecar recovery and replay analysis
  with real hitch captures.
- Model-specific physical sensor/reference checks and multi-GPU identity.
- Installer failure after replacement, service-start failure recovery and
  alternate install-directory permissions on disposable Windows.
- Repeat exact-byte installation and production UI boundary checks for the next
  tagged/release candidate.
- Narrator/sensor-row accessibility and simultaneous Windows-session ownership.

Signing remains deferred by choice. Public stable promotion and public asset
availability are separate from this local in-place refresh.

## Blackwell GPU hotspot development check (2026-11-26)

- Added a signed, checksum-pinned NVIDIA PawnIO module to the privileged collector;
  only the read-only six-channel thermal operation is called on RTX 50-series
  adapters with validated NVAPI PCI bus/slot identities. Unsupported hardware is
  also rejected by the module's vendor/class/architecture checks.
- The hottest valid channel is published as GPU Hot Spot temperature, with a
  PCI-address-based sensor ID and normal graphics/OSD selection. No core or memory
  reading is substituted. Failed/invalid reads are omitted and retry after 5 s.
- An isolated elevated probe collected ten live RTX 5090 readings successfully:
  78.8438–80.125 C. Local evidence: `out/hotspot-live-20261126.txt`.
- Initial isolated test did not replace the installed app/service. Subsequent
  user-authorized reconciliation identified the installed September 23 binaries
  as exact SHA-256 matches for worktree `368f` (app, service and updater).
- All modified and new source files from that worktree were preserved in this
  checkout. Overlapping-file comparison shows only the hotspot additions, tests,
  qualification notes and version bump to 2.0.16; the source worktree is untouched.
- Reconciled 2.0.16 built successfully and all three CTest suites passed. The normal
  installer exited 0. All three installed executables match the new build hashes;
  service is automatic/running. Settings retained identical SHA-256 before/after
  installation, and one shared desktop shortcut remains.
- Installed-service bridge reports the RTX 5090 hotspot (46.5 C during check).
  Visual inspection confirms the Graphics hotspot row, live/min/max values,
  existing orange theme and Favorites interface. OSD selection was not changed.
- Local rollback artifacts: `out/reconcile-20261126` contains the previous install,
  settings, shortcut and both source-change snapshots. Setup log is in that folder.
- Still required before release: independent reference-temperature comparison,
  multi-GPU check, aggregate overhead measurement,
  before stable promotion. Module provenance was subsequently verified against
  official PawnIO.Modules 0.2.12; the matching release's source archive is now
  included in `third_party/pawnio` with its checksum in THIRD_PARTY_NOTICES.md.
