# HardwareScope 2.0 architecture

## Non-negotiable rules

1. Hardware access never runs on the window thread.
2. Rendering never waits for hardware access, ETW, storage I/O, settings I/O, or networking.
3. Snapshot publication is bounded and cannot grow with runtime.
4. The UI paints only visible sensor rows and only after Windows asks it to paint.
5. Window movement and resizing are native non-client operations handled by DWM.
6. Expensive providers use independent polling schedules and cache static metadata.
7. The stable 1.x build remains available until native sensor and updater parity is verified.
8. The main telemetry window defaults to software Direct2D to avoid GPU-driver memory, thread, and handle overhead.

## Process model

The desktop application runs without elevation. A separate LocalSystem service
collects privileged sensors using the installed official PawnIO runtime and
embedded modules. The service starts PresentMon only for requested game capture.
The updater is a separate native executable that runs only during an update.

## Data flow

```text
Native providers -> polling coordinator -> local SensorSnapshot
                                             |
                                         SnapshotStore
                                             |
                         WM_APP_SNAPSHOT -> Direct2D renderer

Game detector -> control pipe -> service/PresentMon control thread -> shared snapshot -> UI worker
                                                       |
                                  FrameSamples.v2 bounded ring -> frame history -> OSD envelope

UI snapshot + drained frames -> bounded 8-batch queue -> optional CSV recorder thread
```

The worker builds a complete snapshot locally and publishes it in one operation. A
short mutex protects only the bounded snapshot memory copy; it never encloses
hardware collection or I/O. The renderer copies the most recent snapshot and never
walks provider objects. This deliberately favors a small, provably coherent critical
section over a complex lock-free protocol.

Session recording is explicitly user-started, stops after 15 minutes or an
aggregate 64 MB, and uses a bounded eight-batch queue. Sensor CSV remains the
compatible base format. The optional frame CSV and metadata sidecars define the
QPC timebase, producer/game identity, metric evaluation endpoints, capture
availability, loss, and whether the recorded suffix contains enough consecutive
frames to replay the displayed 1% low. Pre-recording frames are explicitly not
claimed. Slow storage can drop recording batches, but cannot block sensor
collection or rendering. Per-game overlay
profiles are small local configuration records; applying one changes only the
desktop presentation settings and does not alter collection or hardware state.

PresentMon process lifecycle and synchronous ETW control calls run on a dedicated
service control thread. A slow start, flush, or stop therefore cannot delay the
hardware collection loop's shared-snapshot publication cadence.

The aggregate `Global\\HardwareScope.SensorBridge.v4` mapping remains unchanged.
Per-present intervals use the separate, versioned
`Global\\HardwareScope.FrameSamples.v2` mapping: a 4,096-record single-producer
ring with a producer instance/heartbeat, 64-bit QPC timestamps, nanosecond
durations, per-record process identity, segment generations, seqlock publication
stamps, exact statistic-evaluation watermarks, and explicit overwrite counts.
The desktop reconnects a stale retained mapping and keeps a separate bounded
131,072-point history (enough for five minutes at 400+ FPS). For a frametime graph it
reduces all visible intervals into per-pixel minimum/maximum buckets, so a
single hitch remains visible even when many frames occupy one horizontal pixel.
Requested and retained coverage are reported separately. No sample is fabricated
during a capture gap or while a game stops presenting. A same-game service
restart breaks the line without discarding valid history; a confirmed game
identity change clears it.

## Provider boundaries

Providers expose discovery, static metadata, polling cadence, and value collection.
The experimental direct ETW engine is built only into HardwareScopeNativeFpsProbe;
it is not a runtime fallback. Production frame analysis uses PresentMon's CSV stream.

The control pipe retains its nonblocking connection between polls. The service
connects anonymously, checks the server executable against the installed sibling
HardwareScope.exe, and expires an abandoned FPS request after 15 seconds
(up to 32 seconds at the slowest hardware polling interval).
Snapshots older than five seconds are rejected so stopped collection cannot look live.
These are failure-handling boundaries, not process isolation for every provider:
a native provider crash can still terminate its hosting process.
