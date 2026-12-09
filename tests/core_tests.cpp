#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/amd_gpu_provider.hpp"
#include "hardwarescope/ddr5_temperature_provider.hpp"
#include "hardwarescope/frame_rate_tracker.hpp"
#include "hardwarescope/frame_telemetry.hpp"
#include "hardwarescope/frame_sample_bridge.hpp"
#include "hardwarescope/file_verification.hpp"
#include "hardwarescope/monitoring_control.hpp"
#include "hardwarescope/game_detector.hpp"
#include "hardwarescope/game_profiles.hpp"
#include "hardwarescope/graph_model.hpp"
#include "hardwarescope/legacy_settings_migration.hpp"
#include "hardwarescope/osd_model.hpp"
#include "hardwarescope/presentmon_fps_runner.hpp"
#include "hardwarescope/nvidia_gpu_provider.hpp"
#include "hardwarescope/nct6687_provider.hpp"
#include "hardwarescope/sensor_snapshot.hpp"
#include "hardwarescope/sensor_explanations.hpp"
#include "hardwarescope/service_path.hpp"
#include "hardwarescope/sensor_view_model.hpp"
#include "hardwarescope/sensor_worker.hpp"
#include "hardwarescope/session_recorder.hpp"
#include "hardwarescope/storage_temperature_provider.hpp"
#include "hardwarescope/startup_registration.hpp"
#include "hardwarescope/ui_palette.hpp"
#include "hardwarescope/update_manifest.hpp"
#include "hardwarescope/window_regions.hpp"

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>

namespace hardwarescope {
struct SensorProviderTestAccess {
    static bool FailedRefreshDropsCache() {
        Nct6687Provider board;
        board.available_ = true;
        board.cached_sensor_count_ = 1U;
        board.Refresh(); // null lock: must never touch hardware
        Ddr5TemperatureProvider memory;
        memory.available_ = true;
        memory.cached_sensor_count_ = 1U;
        memory.Refresh();
        const bool invalidated = board.cached_sensor_count_ == 0U && memory.cached_sensor_count_ == 0U;
        board.cached_sensor_count_ = 1U;
        memory.cached_sensor_count_ = 1U;
        board.last_refresh_ = {};
        memory.last_refresh_ = {};
        board.Refresh(); memory.Refresh();
        return invalidated && board.cached_sensor_count_ == 0U && memory.cached_sensor_count_ == 0U;
    }
};
}

namespace {

int failures = 0;

void Expect(const bool condition, const char* const message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

void TestWindowRegions() {
    using hardwarescope::HitTestWindowRegion;
    Expect(HitTestWindowRegion(1200, 800, 1, 1, 7, 86, 138) == HTTOPLEFT, "top-left resize corner");
    Expect(HitTestWindowRegion(1200, 800, 1198, 1, 7, 86, 138) == HTTOPRIGHT, "top-right resize corner");
    Expect(HitTestWindowRegion(1200, 800, 400, 40, 7, 86, 138) == HTCAPTION, "empty header is native caption");
    Expect(HitTestWindowRegion(1200, 800, 1100, 40, 7, 86, 138) == HTCLIENT, "window controls remain interactive");
    Expect(HitTestWindowRegion(1200, 800, 400, 200, 7, 86, 138) == HTCLIENT, "sensor content remains client area");
    Expect(HitTestWindowRegion(1200, 800, 1, 400, 7, 86, 138) == HTLEFT, "left resize edge");
    Expect(HitTestWindowRegion(1200, 800, 400, 798, 7, 86, 138) == HTBOTTOM, "bottom resize edge");
}

void TestSnapshotStore() {
    hardwarescope::SnapshotStore store;
    hardwarescope::SensorSnapshot first{};
    first.sequence = 42;
    first.count = 1;
    first.sensors[0].id = 7;
    first.sensors[0].current = 55.5;
    store.Publish(first);
    const auto copy = store.ReadLatest();
    Expect(copy.sequence == 42, "snapshot sequence survives publication");
    Expect(copy.count == 1, "snapshot sensor count survives publication");
    Expect(copy.sensors[0].current == 55.5, "snapshot value survives publication");
    Expect(hardwarescope::kMaxSensors == 512U, "snapshot capacity covers high-thread-count systems");
    Expect(sizeof(hardwarescope::SensorSnapshot) <= 160U * 1024U, "snapshot stays compact and bounded");

    first.count = static_cast<std::uint32_t>(hardwarescope::kMaxSensors);
    first.sensors.back().id = 0x512U;
    first.sensors.back().current = 99.5;
    store.Publish(first);
    hardwarescope::SensorSnapshot full_copy{};
    store.ReadLatest(full_copy);
    Expect(full_copy.count == hardwarescope::kMaxSensors, "full 512-sensor snapshot survives publication");
    Expect(full_copy.sensors.back().id == 0x512U && full_copy.sensors.back().current == 99.5,
        "last full-capacity sensor survives bounded copy");

    hardwarescope::SnapshotStore concurrent_store;
    constexpr std::uint64_t iterations = 20'000;
    std::atomic<bool> writer_done{};
    std::atomic<bool> monotonic{true};
    std::thread writer([&] {
        hardwarescope::SensorSnapshot snapshot{};
        snapshot.count = 1;
        for (std::uint64_t sequence = 1; sequence <= iterations; ++sequence) {
            snapshot.sequence = sequence;
            snapshot.sensors[0].current = static_cast<double>(sequence);
            concurrent_store.Publish(snapshot);
        }
        writer_done.store(true, std::memory_order_release);
    });

    std::array<std::thread, 4> readers;
    for (auto& reader : readers) {
        reader = std::thread([&] {
            std::uint64_t previous = 0;
            while (!writer_done.load(std::memory_order_acquire)) {
                const auto snapshot = concurrent_store.ReadLatest();
                if (snapshot.sequence < previous) monotonic.store(false, std::memory_order_release);
                previous = snapshot.sequence;
            }
        });
    }
    writer.join();
    for (auto& reader : readers) reader.join();
    const auto final = concurrent_store.ReadLatest();
    Expect(monotonic.load(std::memory_order_acquire), "concurrent snapshot reads never move backward");
    Expect(final.sequence == iterations, "concurrent publication exposes final snapshot");
}

void WorkerCallback(void* const context, const std::uint64_t sequence) noexcept {
    static_cast<std::atomic<std::uint64_t>*>(context)->store(sequence, std::memory_order_release);
}

void TestSensorWorker() {
    hardwarescope::SnapshotStore store;
    std::atomic<std::uint64_t> sequence{};
    hardwarescope::SensorWorker worker(store, &WorkerCallback, &sequence, hardwarescope::SensorWorkerMode::synthetic);
    worker.Start(std::chrono::milliseconds{100});
    std::this_thread::sleep_for(std::chrono::milliseconds{360});
    const auto before_reset = sequence.load(std::memory_order_acquire);
    worker.RequestMinMaxReset();
    for (int attempt{}; attempt < 500 && sequence.load(std::memory_order_acquire) <= before_reset; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    const auto reset_snapshot = store.ReadLatest();
    const auto reset_applied = std::all_of(
        reset_snapshot.sensors.begin(),
        reset_snapshot.sensors.begin() + reset_snapshot.count,
        [](const hardwarescope::SensorValue& sensor) {
            return !sensor.available || (sensor.minimum == sensor.current && sensor.maximum == sensor.current);
        });
    worker.Stop();
    Expect(!worker.Running(), "sensor worker stops cleanly");
    Expect(sequence.load(std::memory_order_acquire) >= 3, "sensor worker publishes on its independent schedule");
    const auto snapshot = store.ReadLatest();
    Expect(snapshot.sequence == sequence.load(std::memory_order_acquire), "worker callback and snapshot agree");
    Expect(snapshot.count == 7, "synthetic provider supplies expected foundation sensors");
    Expect(snapshot.collection_microseconds < 50'000, "synthetic collection stays outside a UI-frame budget");
    Expect(reset_applied, "manual Min/Max reset starts a fresh extrema session on the next sample");
}

void TestSensorPublishCadence() {
    using namespace std::chrono_literals;
    using hardwarescope::FpsCaptureState;
    Expect(hardwarescope::DeriveFpsCaptureState(false, 42U, true) == FpsCaptureState::disabled
        && hardwarescope::DeriveFpsCaptureState(true, 0U, false) == FpsCaptureState::looking_for_game
        && hardwarescope::DeriveFpsCaptureState(true, 42U, false) == FpsCaptureState::waiting_for_frames
        && hardwarescope::DeriveFpsCaptureState(true, 42U, true) == FpsCaptureState::live,
        "FPS capture states derive deterministically from enablement, target and frame availability");
    Expect(hardwarescope::SelectSensorPublishInterval(750ms, 100U, true, true, false) == 500ms,
        "FPS discovery uses a bounded 500ms probe rather than the fast frame cadence");
    Expect(hardwarescope::SelectSensorPublishInterval(10000ms, 50U, true, true, false) == 500ms,
        "slow hardware polling does not delay first-frame discovery by ten seconds");
    Expect(hardwarescope::SelectSensorPublishInterval(100ms, 50U, true, false, false) == 100ms,
        "discovery never slows an already faster hardware cadence");
    Expect(hardwarescope::SelectSensorPublishInterval(750ms, 100U, true, true, true) == 100ms,
        "a real game FPS sample switches publishing to the independent low-latency cadence");
    Expect(hardwarescope::SelectSensorPublishInterval(750ms, 100U, false, true, true) == 750ms,
        "disabled FPS never accelerates sensor publishing");
}

void TestFpsEventFreshness() {
    using namespace hardwarescope;
    PresentMonCsvStream csv;
    // Real field names verified by offline replay of upstream v2.4.1's trace.
    constexpr auto header = "Application,ProcessID,SwapChainAddress,TimeInQPC,CPUStartQPC,MsBetweenPresents";
    static_cast<void>(csv.Consume(header, 42, 10000, 100000, 10000));
    auto frame = csv.Consume("game.exe,42,0xA,99500,50000,4000", 42, 10000, 100000, 10000);
    Expect(frame && frame->milliseconds == 4000 && frame->present_tick_milliseconds == 9950,
        "fresh Present timestamp keeps a genuine four-second hitch despite an old CPU-start timestamp");
    Expect(!csv.Consume("game.exe,42,0xB,60000,50000,10", 42, 10000, 100000, 10000), "buffered foreign frame is not fresh");
    frame = csv.Consume("game.exe,42,0xA,100000,99900,10", 42, 10000, 100000, 10000);
    Expect(frame && !frame->new_stream, "stale foreign stream cannot reset selected history");
    Expect(!csv.Consume("game.exe,42,0xA,60000,50000,10", 42, 10000, 100000, 10000), "buffered selected frame is rejected");
    frame = csv.Consume("game.exe,42,0xA,100000,99900,10", 42, 10000, 100000, 10000);
    Expect(frame && frame->new_stream, "fresh recovery after skipped stale data resets statistics");
    Expect(!csv.Consume("game.exe,42,0xA,100001,99900,10", 42, 10000, 100000, 10000), "future event timestamp rejected");
    Expect(!csv.Consume("game.exe,42,0xA,nan,99900,10", 42, 10000, 100000, 10000), "malformed timestamp rejected");
    PresentMonCsvStream missing;
    static_cast<void>(missing.Consume("ProcessID,SwapChainAddress,MsBetweenPresents", 42, 10000, 100000, 10000));
    Expect(!missing.Consume("42,0xA,10", 42, 10000, 100000, 10000), "production freshness mode refuses a header without Present QPC time");
}

void TestPresentMonFlushKeepalive() {
    using hardwarescope::PresentMonFlushKeepalive;
    PresentMonFlushKeepalive keepalive;
    ULONGLONG now = 1'000U;
    ULONG result = ERROR_SUCCESS;
    ULONGLONG call_duration{};
    unsigned calls{};
    bool correct_session = true;
    const auto clock = [&]() noexcept { return now; };
    const auto flush = [&](const wchar_t* const session) noexcept {
        ++calls;
        correct_session &= std::wstring_view{session} == L"HardwareScopePresentMon";
        now += call_duration;
        return result;
    };
    const auto poll = [&](const std::uint32_t requested, const std::uint32_t active,
        const bool child_alive, const wchar_t* const session = L"HardwareScopePresentMon") noexcept {
        return keepalive.Poll(requested, active, child_alive, session, clock, flush);
    };

    Expect(!poll(0U, 0U, true) && !poll(42U, 43U, true) && !poll(42U, 42U, false)
        && !poll(42U, 42U, true, nullptr) && calls == 0U,
        "disabled, changed-target, dead-child and unnamed sessions never request a flush");
    call_duration = 12U;
    Expect(poll(42U, 42U, true) && calls == 1U && correct_session,
        "live matching target flushes the configured production session");
    call_duration = 0U;
    now = 1'111U;
    Expect(!poll(42U, 42U, true) && calls == 1U,
        "successful flush waits 100ms from completion, not from call start");
    now = 1'112U;
    Expect(poll(42U, 42U, true) && calls == 2U, "successful flush retries at its 100ms deadline");

    result = ERROR_ACCESS_DENIED;
    now = 2'000U;
    Expect(poll(42U, 42U, true) && calls == 3U, "ordinary ETW control error is observed");
    now = 6'999U;
    Expect(!poll(42U, 42U, true) && calls == 3U,
        "ordinary ETW control error backs off for five seconds");
    result = ERROR_WMI_INSTANCE_NOT_FOUND;
    now = 7'000U;
    Expect(poll(42U, 42U, true) && calls == 4U,
        "missing startup session uses the fast retry rather than five-second backoff");
    now = 7'099U;
    Expect(!poll(42U, 42U, true) && calls == 4U, "missing-session retry remains bounded at 100ms");
    now = 7'100U;
    Expect(poll(42U, 42U, true) && calls == 5U, "missing-session retry occurs at 100ms");

    keepalive.Reset(); // Stop before a replacement child/target starts.
    now = 7'101U;
    Expect(!poll(43U, 42U, true) && poll(43U, 43U, true) && calls == 6U,
        "target restart resets the old deadline without flushing the previous target");
}

void TestPresentMonRestartThrottle() {
    hardwarescope::PresentMonRestartThrottle throttle;
    Expect(!throttle.NeedsTransition(0U, 0U, false, 1'000U),
        "disabled capture does not start a child");
    Expect(throttle.NeedsTransition(42U, 0U, false, 1'000U),
        "a new target starts immediately");

    throttle.Arm(1'000U); // The first child was created but exited quickly.
    Expect(!throttle.NeedsTransition(42U, 42U, false, 1'001U)
        && !throttle.NeedsTransition(42U, 42U, false, 2'999U)
        && throttle.NeedsTransition(42U, 42U, false, 3'000U),
        "successful creation followed by quick exit cannot cause an unthrottled respawn");

    throttle.Arm(3'000U); // A same-target restart also retains its deadline.
    Expect(!throttle.NeedsTransition(42U, 42U, false, 3'050U)
        && throttle.NeedsTransition(42U, 42U, false, 5'000U),
        "repeated quick exits are limited to one same-target start every two seconds");
    Expect(!throttle.NeedsTransition(42U, 42U, true, 5'000U),
        "a live child does not restart when the deadline expires");
    Expect(throttle.NeedsTransition(43U, 42U, false, 3'050U)
        && throttle.NeedsTransition(0U, 42U, true, 3'050U),
        "target changes and capture disable bypass the same-target restart throttle");
    throttle.Arm(3'050U); // The replacement target's first start gets a fresh deadline.
    Expect(!throttle.NeedsTransition(43U, 43U, false, 3'051U)
        && throttle.NeedsTransition(43U, 43U, false, 5'050U),
        "a replacement target is throttled only after its own first start");
}

void TestPresentMonSnapshotOrdering() {
    using namespace hardwarescope;
    struct SignalingMutex final {
        std::mutex mutex{};
        std::atomic<bool> lock_attempted{};
        void lock() noexcept {
            lock_attempted.store(true, std::memory_order_release);
            mutex.lock();
        }
        void unlock() noexcept { mutex.unlock(); }
    } mutex;
    std::atomic<std::uint32_t> clock_calls{};
    std::uint64_t last_frame_tick = 900U;
    std::uint64_t last_frame_qpc = 4'900U;
    PresentMonFpsReading reading{};

    std::unique_lock writer_lock{mutex};
    mutex.lock_attempted.store(false, std::memory_order_release);
    std::jthread reader([&]() noexcept {
        reading = CapturePresentMonSnapshot(mutex, [&]() noexcept {
            clock_calls.fetch_add(1U, std::memory_order_relaxed);
            return PresentMonSnapshotTime{1'000U, 5'001U};
        }, [&](const PresentMonSnapshotTime time) noexcept {
            PresentMonFpsReading captured{};
            captured.available = PresentMonFrameIsFresh(time.tick_milliseconds, last_frame_tick);
            captured.frame_qpc = last_frame_qpc;
            captured.low_frame_qpc = 4'000U;
            captured.evaluation_qpc = time.qpc;
            return captured;
        });
    });
    while (!mutex.lock_attempted.load(std::memory_order_acquire)) std::this_thread::yield();
    Expect(clock_calls.load(std::memory_order_relaxed) == 0U,
        "snapshot clock is not sampled after lock attempt while the frame writer holds the mutex");
    // Reproduce the old ordering: a frame publishes after a hypothetical
    // pre-lock clock read. The real synchronized clock must run afterward.
    last_frame_tick = 1'100U;
    last_frame_qpc = 5'000U;
    writer_lock.unlock();
    reader.join();
    const auto statistics = BuildFrameTelemetryStatistics(reading, true);
    Expect(clock_calls.load(std::memory_order_relaxed) == 1U && reading.available,
        "a frame tick newer than the sampled millisecond clock cannot underflow into stale data");
    Expect(statistics.evaluation_qpc >= statistics.last_interval_qpc
            && statistics.low_evaluation_qpc == 4'000U,
        "statistics evaluation follows the included frame while preserving the cached-low endpoint");

    const auto stale = CapturePresentMonSnapshot(mutex,
        []() noexcept { return PresentMonSnapshotTime{4'001U, 8'001U}; },
        [](const PresentMonSnapshotTime time) noexcept {
            return PresentMonFrameIsFresh(time.tick_milliseconds, 1'000U);
        });
    Expect(!stale, "genuinely stale PresentMon data still expires after 2.5 seconds");

    std::uint64_t previous_evaluation{};
    bool endpoints_coherent = true;
    for (std::uint64_t frame_qpc = 9'000U; frame_qpc != 9'004U; ++frame_qpc) {
        const auto captured = CapturePresentMonSnapshot(mutex,
            [frame_qpc]() noexcept { return PresentMonSnapshotTime{2'000U, frame_qpc + 1U}; },
            [frame_qpc](const PresentMonSnapshotTime time) noexcept {
                PresentMonFpsReading value{};
                value.frame_qpc = frame_qpc;
                value.evaluation_qpc = time.qpc;
                return value;
            });
        const auto evaluated = BuildFrameTelemetryStatistics(captured, true);
        endpoints_coherent = endpoints_coherent
            && evaluated.evaluation_qpc >= evaluated.last_interval_qpc
            && evaluated.evaluation_qpc >= previous_evaluation;
        previous_evaluation = evaluated.evaluation_qpc;
    }
    Expect(endpoints_coherent,
        "successive included frames keep monotonic coherent evaluation endpoints");
}

void TestGraphOutageClock() {
    using namespace hardwarescope;
    AppSettings settings;
    settings.osd_graph_sensor_count = 1;
    settings.osd_graph_sensor_ids[0] = 1;
    settings.osd_graph_history_seconds = 5;
    settings.refresh_interval_ms = 750;
    const auto history = std::make_unique<GraphHistory>();
    const auto snapshot = std::make_unique<SensorSnapshot>();
    history->Configure(settings);
    snapshot->count = 1; snapshot->sequence = 1;
    snapshot->sensors[0].id = 1; snapshot->sensors[0].unit = SensorUnit::celsius;
    snapshot->sensors[0].available = true; snapshot->sensors[0].current = 42.0;
    history->Update(*snapshot, 1000);
    static_cast<void>(history->AdvanceTime(3000));
    Expect(history->Series(0).available, "graph tolerates normal producer jitter");
    static_cast<void>(history->AdvanceTime(3500));
    Expect(!history->Series(0).available && history->Series(0).count == 1,
        "outage clock marks last value unavailable without manufacturing samples");
    history->SetPaused(true);
    Expect(!history->AdvanceTime(9000) && history->LatestTick() == 3500, "explicit graph pause freezes the clock");
    history->SetPaused(false);
    static_cast<void>(history->AdvanceTime(9000));
    Expect(history->Series(0).count == 0, "timer-only aging expires history with no producer callbacks");
    snapshot->sequence = 2; history->Update(*snapshot, 10000);
    Expect(history->Series(0).count == 1 && history->Series(0).BreakBefore(0), "outage recovery starts a new line segment");
    settings.refresh_interval_ms = 10000; settings.osd_graph_history_seconds = 60;
    history->Configure(settings); snapshot->sequence = 3; history->Update(*snapshot, 1000);
    static_cast<void>(history->AdvanceTime(11000));
    Expect(history->Series(0).available, "ten-second polling does not falsely stale at the fast graph interval");
    static_cast<void>(history->AdvanceTime(21000));
    Expect(!history->Series(0).available, "slow producer still has a bounded outage deadline");
}

void TestGraphHistory() {
    hardwarescope::AppSettings settings{};
    settings.osd_graph_sensor_ids = {101U, 102U, 0U, 0U};
    settings.osd_graph_sensor_count = 2U;
    settings.osd_graph_history_seconds = 5U;
    settings.osd_graph_refresh_interval_ms = 100U;
    settings.osd_graph_scale_mode = hardwarescope::GraphScaleMode::fixed;
    hardwarescope::GraphHistory history;
    history.Configure(settings);

    hardwarescope::SensorSnapshot snapshot{};
    snapshot.count = 2U;
    snapshot.sensors[0].id = 101U;
    snapshot.sensors[0].kind = hardwarescope::SensorKind::temperature;
    snapshot.sensors[0].unit = hardwarescope::SensorUnit::celsius;
    snapshot.sensors[0].available = true;
    static_cast<void>(wcscpy_s(snapshot.sensors[0].name.data(), snapshot.sensors[0].name.size(), L"CPU temperature"));
    snapshot.sensors[1] = snapshot.sensors[0];
    snapshot.sensors[1].id = 102U;
    static_cast<void>(wcscpy_s(snapshot.sensors[1].name.data(), snapshot.sensors[1].name.size(), L"GPU temperature"));
    for (std::uint64_t sample{}; sample < 60U; ++sample) {
        snapshot.sequence = sample + 1U;
        snapshot.sensors[0].current = 40.0 + static_cast<double>(sample % 10U);
        snapshot.sensors[1].current = 55.0 + static_cast<double>(sample % 5U);
        history.Update(snapshot, 1'000U + sample * 100U);
    }
    Expect(history.SeriesCount() == 2U, "graph history supports synchronized multi-sensor series");
    Expect(history.Series(0).count == 50U && history.Series(1).count == 50U,
        "graph history scrolls within its fixed time window");
    Expect(std::abs(history.Series(0).Sample(49U) - 49.0) < 0.001,
        "graph history keeps the newest sample on the right edge");
    Expect(history.Series(0).Timestamp(49U) == 6'900U,
        "graph history retains actual timestamps for a stable time axis");
    const auto fixed = history.Range();
    Expect(fixed.minimum == 20.0 && fixed.maximum == 100.0,
        "temperature graphs use a stable sensor-aware fixed range");
    history.SetPaused(true);
    snapshot.sequence = 100U;
    history.Update(snapshot, 8'000U);
    Expect(history.Series(0).count == 50U, "paused graphs stop accepting new samples");
    auto cosmetic = settings;
    cosmetic.osd_graph_line_thickness_px = 2U;
    Expect(!history.Configure(cosmetic) && history.Paused() && history.Series(0).count == 50U,
        "cosmetic graph settings preserve a paused frozen snapshot");
    auto changed_source = cosmetic;
    changed_source.osd_graph_sensor_ids[0] = 103U;
    Expect(history.Configure(changed_source) && !history.Paused()
            && history.Series(0).count == 0U,
        "a paused sensor-source change invalidates history and explicitly resumes the graph");

    auto timing_history = std::make_unique<hardwarescope::GraphHistory>();
    static_cast<void>(timing_history->Configure(settings));
    timing_history->SetPaused(true);
    auto changed_duration = settings;
    ++changed_duration.osd_graph_history_seconds;
    Expect(timing_history->Configure(changed_duration) && !timing_history->Paused(),
        "a paused history-duration change explicitly resumes the invalidated graph");
    timing_history->SetPaused(true);
    auto changed_refresh = changed_duration;
    changed_refresh.osd_graph_refresh_interval_ms += 50U;
    Expect(timing_history->Configure(changed_refresh) && !timing_history->Paused(),
        "a paused graph-refresh change explicitly resumes the invalidated graph");
    timing_history->Clear();
    Expect(timing_history->Series(0).count == 0U,
        "graph reset clears every series without reallocating");
}

void TestSettingsStore() {
    namespace fs = std::filesystem;
    auto path = fs::temp_directory_path() / (L"HardwareScopeNativeSettings-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    hardwarescope::SettingsStore store{path};
    hardwarescope::AppSettings settings{};
    settings.refresh_interval_ms = 50U;
    settings.theme = hardwarescope::Theme::midnight;
    settings.text_color_rgb = 0x1ABCDEFU;
    settings.cpu_temperature_color_rgb = 0x123456U;
    settings.cpu_usage_color_rgb = hardwarescope::AppSettings::kMatchAccentColor;
    settings.graphics_color_rgb = 0x1ABCDEFU;
    settings.interface_text_scale_percent = 999U;
    settings.high_contrast = true;
    settings.onboarding_completed = true;
    settings.start_with_windows = true;
    settings.start_minimized = true;
    settings.reset_min_max_on_startup = false;
    settings.reset_min_max_on_game_launch = true;
    settings.reset_min_max_interval_minutes = 99'999U;
    settings.osd_position = hardwarescope::OsdPosition::bottom_right;
    settings.osd_layout = hardwarescope::OsdLayout::horizontal;
    settings.osd_opacity_percent = 7U;
    settings.osd_scale_percent = 999U;
    settings.osd_spacing_px = 999U;
    settings.osd_background = true;
    settings.easy_temperature_mask = hardwarescope::easy_cpu_package | hardwarescope::easy_gpu_core;
    settings.fps_color_rgb = 0xFF7700U;
    settings.fps_scale_percent = 175U;
    settings.fps_separate_position = true;
    settings.fps_osd_position = hardwarescope::OsdPosition::top_right;
    settings.fps_refresh_interval_ms = 1U;
    settings.fps_smoothing_interval_ms = 9'999U;
    settings.fps_one_percent_low_enabled = false;
    settings.frame_budget_guide_enabled = true;
    settings.target_frames_per_second = 144U;
    settings.record_frame_samples = true;
    settings.osd_graph_enabled = true;
    settings.osd_graph_sensor_id = 0x1234'5678'9ABC'DEF0ULL;
    settings.osd_graph_sensor_ids = {0x1234'5678'9ABC'DEF0ULL, 77U, 0U, 0U};
    settings.osd_graph_sensor_count = 2U;
    settings.osd_graph_history_seconds = 999U;
    settings.osd_graph_refresh_interval_ms = 1U;
    settings.osd_graph_width_px = 999U;
    settings.osd_graph_height_px = 1U;
    settings.osd_graph_scale_mode = hardwarescope::GraphScaleMode::custom;
    settings.osd_graph_custom_minimum = -25.5;
    settings.osd_graph_custom_maximum = 175.25;
    settings.osd_graph_line_thickness_px = 99U;
    settings.osd_graph_grid = false;
    settings.osd_graph_labels = false;
    settings.osd_graph_colors_rgb[1] = 0x1ABCDEFU;
    settings.floating_graph_enabled = true;
    settings.floating_graph_topmost = false;
    settings.floating_graph_x = 321;
    settings.floating_graph_y = 123;
    settings.floating_graph_width_px = 99U;
    settings.floating_graph_height_px = 9'999U;
    settings.automatic_updates = false;
    settings.update_snooze_until_unix_seconds = 4'102'444'800ULL;
    settings.skipped_update_major = 2U;
    settings.skipped_update_minor = 1U;
    settings.skipped_update_patch = 7U;
    settings.collapsed_sections = 0x15U;
    settings.favorites_only = false;
    settings.favorites_initialized = true;
    Expect(settings.AddFavorite(31U), "first favorite sensor can be added");
    Expect(settings.AddFavorite(44U), "second favorite sensor can be added");
    Expect(!settings.AddFavorite(31U), "duplicate favorite sensor is rejected");
    Expect(settings.RemoveFavorite(31U) && !settings.IsFavorite(31U), "favorite sensor can be removed");
    Expect(!settings.RemoveFavorite(99U), "removing an unknown favorite is a no-op");
    Expect(settings.AddFavorite(31U), "removed favorite can be added again");
    Expect(settings.PinSensor(10U), "first sensor can be pinned");
    Expect(settings.PinSensor(22U), "second sensor can be pinned");
    Expect(!settings.PinSensor(10U), "duplicate pinned sensor is rejected");
    Expect(settings.UnpinSensor(10U) && !settings.IsSensorPinned(10U), "pinned sensor can be removed without disturbing other selections");
    Expect(!settings.UnpinSensor(99U), "removing an unknown pinned sensor is a no-op");
    Expect(settings.PinSensor(10U), "removed sensor can be pinned again");
    settings.osd_sensor_order_ids = {22U, 10U, 22U};
    settings.osd_sensor_order_count = 3U;
    Expect(store.Save(settings), "settings save is atomic and succeeds");

    hardwarescope::AppSettings loaded{};
    loaded.show_osd = false;
    Expect(store.Load(loaded), "saved settings load successfully");
    Expect(loaded.refresh_interval_ms == 100U, "refresh milliseconds clamp to safe minimum");
    Expect(loaded.theme == hardwarescope::Theme::midnight, "midnight theme round-trips");
    Expect(loaded.text_color_rgb == 0xABCDEFU, "text color is normalized to RGB");
    Expect(loaded.cpu_temperature_color_rgb == 0x123456U, "CPU temperature color round-trips independently");
    Expect(loaded.cpu_usage_color_rgb == hardwarescope::AppSettings::kMatchAccentColor, "category colors can continue matching the accent");
    Expect(loaded.graphics_color_rgb == 0xABCDEFU, "category colors are normalized to RGB");
    Expect(loaded.interface_text_scale_percent == 130U && loaded.high_contrast && loaded.onboarding_completed,
        "accessibility and onboarding settings clamp and round-trip");
    Expect(loaded.start_with_windows && loaded.start_minimized, "startup settings round-trip");
    Expect(!loaded.reset_min_max_on_startup && loaded.reset_min_max_on_game_launch
            && loaded.reset_min_max_interval_minutes == 10'080U,
        "Min/Max reset triggers clamp and round-trip");
    Expect(loaded.show_osd, "unmodified OSD setting retains its saved default");
    Expect(loaded.osd_position == hardwarescope::OsdPosition::bottom_right, "OSD position round-trips");
    Expect(loaded.osd_layout == hardwarescope::OsdLayout::horizontal, "horizontal OSD layout round-trips");
    Expect(loaded.osd_opacity_percent == 10U, "OSD opacity clamps to safe minimum");
    Expect(loaded.osd_scale_percent == 250U, "OSD scale clamps to safe maximum");
    Expect(loaded.osd_spacing_px == 64U, "OSD spacing clamps to safe maximum");
    Expect(loaded.osd_background, "OSD background preference round-trips");
    Expect(loaded.easy_temperature_mask == (hardwarescope::easy_cpu_package | hardwarescope::easy_gpu_core), "EZ Temp selection round-trips");
    Expect(loaded.fps_color_rgb == 0xFF7700U && loaded.fps_scale_percent == 175U, "independent FPS appearance round-trips");
    Expect(loaded.fps_separate_position && loaded.fps_osd_position == hardwarescope::OsdPosition::top_right,
        "independent FPS OSD corner round-trips");
    Expect(loaded.fps_refresh_interval_ms == 50U && loaded.fps_smoothing_interval_ms == 1'250U, "independent FPS timing settings clamp and round-trip");
    Expect(!loaded.fps_one_percent_low_enabled, "rolling 1% low visibility round-trips");
    Expect(loaded.frame_budget_guide_enabled && loaded.target_frames_per_second == 144U
            && loaded.record_frame_samples,
        "target frame budget and optional per-frame recording round-trip");
    Expect(loaded.osd_graph_enabled && loaded.osd_graph_sensor_id == 0x1234'5678'9ABC'DEF0ULL,
        "the live graph and its 64-bit sensor identity round-trip");
    Expect(loaded.osd_graph_sensor_count == 2U && loaded.osd_graph_sensor_ids[1] == 77U,
        "multiple graph sensor identities round-trip");
    Expect(loaded.osd_graph_history_seconds == 300U && loaded.osd_graph_refresh_interval_ms == 50U
            && loaded.osd_graph_width_px == 960U && loaded.osd_graph_height_px == 64U,
        "graph history, refresh, and dimensions clamp to supported limits");
    Expect(loaded.osd_graph_scale_mode == hardwarescope::GraphScaleMode::custom
            && loaded.osd_graph_custom_minimum == -25.5 && loaded.osd_graph_custom_maximum == 175.25,
        "custom graph scale round-trips without losing precision");
    Expect(loaded.osd_graph_line_thickness_px == 4U && !loaded.osd_graph_grid && !loaded.osd_graph_labels
            && loaded.osd_graph_colors_rgb[1] == 0xABCDEFU,
        "graph styling controls normalize and round-trip");
    Expect(loaded.floating_graph_enabled && !loaded.floating_graph_topmost
            && loaded.floating_graph_x == 321 && loaded.floating_graph_y == 123
            && loaded.floating_graph_width_px == 360U && loaded.floating_graph_height_px == 1'440U,
        "floating graph layout and behavior round-trip");
    Expect(!loaded.automatic_updates, "update preference round-trips");
    Expect(loaded.update_snooze_until_unix_seconds == 4'102'444'800ULL,
        "update reminder time round-trips without precision loss");
    Expect(loaded.skipped_update_major == 2U && loaded.skipped_update_minor == 1U && loaded.skipped_update_patch == 7U,
        "skipped update version round-trips");
    Expect(loaded.collapsed_sections == 0x15U, "collapsed sensor sections round-trip");
    Expect(!loaded.favorites_only && loaded.favorites_initialized, "Favorites view state round-trips");
    Expect(loaded.favorite_sensor_count == 2U && loaded.IsFavorite(31U) && loaded.IsFavorite(44U), "favorite sensor IDs round-trip");
    Expect(loaded.pinned_sensor_count == 2U && loaded.IsSensorPinned(10U) && loaded.IsSensorPinned(22U), "pinned sensor IDs round-trip");
    Expect(loaded.osd_sensor_order_count == 2U && loaded.osd_sensor_order_ids[0] == 22U && loaded.osd_sensor_order_ids[1] == 10U,
        "OSD sensor ordering round-trips and removes duplicates");
    loaded.refresh_interval_ms = 333U;
    Expect(store.Save(loaded), "a changed millisecond polling interval saves successfully");
    hardwarescope::AppSettings changed_polling{};
    Expect(store.Load(changed_polling) && changed_polling.refresh_interval_ms == 333U,
        "a changed millisecond polling interval persists exactly");
    auto temporary = path;
    temporary += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId());
    Expect(!fs::exists(temporary), "atomic save leaves no temporary settings file");

    const auto invalid_path = path.parent_path() / (L"HardwareScopeNativeSettings-invalid-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    {
        std::ofstream invalid{invalid_path, std::ios::binary | std::ios::trunc};
        invalid << "not_a_hardwarescope_file=1\n";
    }
    hardwarescope::AppSettings invalid_destination{};
    Expect(!hardwarescope::SettingsStore{invalid_path}.Load(invalid_destination), "settings import rejects files without a schema marker");

    const auto future_path = path.parent_path() / (L"HardwareScopeNativeSettings-future-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    {
        std::ofstream future{future_path, std::ios::binary | std::ios::trunc};
        future << "schema_version=" << hardwarescope::AppSettings::kSchemaVersion + 1U << "\n";
    }
    Expect(!hardwarescope::SettingsStore{future_path}.Load(invalid_destination), "settings import rejects unsupported future schemas");

    const auto previous_schema_path = path.parent_path() / (L"HardwareScopeNativeSettings-previous-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    {
        std::ofstream previous{previous_schema_path, std::ios::binary | std::ios::trunc};
        previous << "schema_version=3\ntheme=2\n";
    }
    hardwarescope::AppSettings previous_schema{};
    Expect(hardwarescope::SettingsStore{previous_schema_path}.Load(previous_schema)
            && previous_schema.onboarding_completed
            && previous_schema.theme == hardwarescope::Theme::midnight,
        "existing users migrate without seeing first-run setup again");

    std::error_code error;
    static_cast<void>(fs::remove(path, error));
    static_cast<void>(fs::remove(invalid_path, error));
    static_cast<void>(fs::remove(future_path, error));
    static_cast<void>(fs::remove(previous_schema_path, error));
}

void TestOsdModel() {
    hardwarescope::SensorSnapshot snapshot{};
    auto set_sensor = [&](const std::uint32_t index,
                          const std::uint64_t id,
                          const hardwarescope::SensorKind kind,
                          const hardwarescope::SensorUnit unit,
                          const wchar_t* name,
                          const wchar_t* hardware,
                          const double current) {
        auto& sensor = snapshot.sensors[index];
        sensor.id = id;
        sensor.kind = kind;
        sensor.unit = unit;
        sensor.available = true;
        static_cast<void>(wcscpy_s(sensor.name.data(), sensor.name.size(), name));
        static_cast<void>(wcscpy_s(sensor.hardware.data(), sensor.hardware.size(), hardware));
        sensor.current = current;
    };
    set_sensor(0, 10U, hardwarescope::SensorKind::temperature, hardwarescope::SensorUnit::celsius, L"Core (Tctl/Tdie)", L"AMD Ryzen CPU", 51.25);
    set_sensor(1, 11U, hardwarescope::SensorKind::temperature, hardwarescope::SensorUnit::celsius, L"GPU Core temperature", L"NVIDIA GPU", 43.5);
    set_sensor(2, 12U, hardwarescope::SensorKind::temperature, hardwarescope::SensorUnit::celsius, L"GPU Memory Junction", L"NVIDIA GPU", 58.0);
    set_sensor(3, hardwarescope::kFpsSensorId, hardwarescope::SensorKind::frame_rate, hardwarescope::SensorUnit::frames_per_second, L"Frame rate", L"Game", 144.0);
    set_sensor(4, hardwarescope::kFpsOnePercentLowSensorId, hardwarescope::SensorKind::frame_rate, hardwarescope::SensorUnit::frames_per_second, L"1% low frame rate", L"Game", 91.0);
    set_sensor(5, hardwarescope::kFpsFrameTimeSensorId, hardwarescope::SensorKind::frame_rate, hardwarescope::SensorUnit::milliseconds, L"Frame time", L"Game", 6.94);
    snapshot.count = 6;

    hardwarescope::AppSettings settings{};
    settings.text_color_rgb = 0x52E0D4U;
    settings.fps_color_rgb = 0xFF7700U;
    settings.osd_layout = hardwarescope::OsdLayout::horizontal;
    const auto items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(items.size() == 5U, "EZ Temp, FPS, and rolling 1% low create five default OSD items");
    Expect(items[0].sensor_id == hardwarescope::kFpsSensorId && items[0].fps && items[0].text == L"FPS 144", "FPS is first and has a compact label");
    Expect(items[1].sensor_id == hardwarescope::kFpsOnePercentLowSensorId && items[1].text == L"1% Low 91", "rolling 1% low follows FPS");
    Expect(items[0].color_rgb == 0xFF7700U && items[2].color_rgb == 0x52E0D4U, "FPS and telemetry use independent colors");
    Expect(items[2].group == hardwarescope::OsdHardwareGroup::cpu, "CPU temperature is grouped as CPU");
    Expect(items[3].group == hardwarescope::OsdHardwareGroup::gpu && items[4].group == hardwarescope::OsdHardwareGroup::gpu, "GPU temperatures share the GPU group");
    Expect(items[2].text.find(L"CPU Tctl/Tdie") == 0U, "CPU OSD label identifies the Tctl/Tdie reading");
    settings.fps_separate_position = true;
    settings.fps_osd_position = hardwarescope::OsdPosition::top_right;
    const auto telemetry_surface = hardwarescope::BuildOsdSurfaceItems(snapshot, settings, false);
    const auto fps_surface = hardwarescope::BuildOsdSurfaceItems(snapshot, settings, true);
    Expect(telemetry_surface.size() == 3U && std::none_of(telemetry_surface.begin(), telemetry_surface.end(), [](const auto& item) { return item.fps; }),
        "a split OSD keeps hardware telemetry on the primary surface");
    Expect(fps_surface.size() == 2U && std::all_of(fps_surface.begin(), fps_surface.end(), [](const auto& item) { return item.fps; }),
        "a split OSD moves FPS and its 1% low to the independent surface");
    snapshot.sensors[3].available = false;
    snapshot.sensors[4].available = false;
    snapshot.sensors[4].current = -1.0;
    const auto warming_items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(warming_items[0].text == L"FPS unavailable" && warming_items[1].text == L"1% Low warming",
        "selected numeric fields stay visible with distinct unavailable and warming placeholders");
    snapshot.sensors[4].current = -2.0;
    const auto unavailable_items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(unavailable_items[1].text == L"1% Low unavailable",
        "a stale or disconnected low is not mislabeled as warm-up");
    snapshot.sensors[3].available = true;
    snapshot.sensors[4].available = true;
    settings.fps_separate_position = false;
    Expect(hardwarescope::IsSensorSelectedForOsd(snapshot.sensors[0], settings), "EZ CPU temperature reports selected in the main OSD column");
    hardwarescope::SetSensorSelectedForOsd(snapshot.sensors[0], settings, false);
    Expect(!hardwarescope::IsSensorSelectedForOsd(snapshot.sensors[0], settings), "main OSD toggle can disable an EZ temperature");
    hardwarescope::SetSensorSelectedForOsd(snapshot.sensors[0], settings, true);
    Expect(settings.IsSensorPinned(snapshot.sensors[0].id), "main OSD toggle can explicitly pin a sensor");

    settings.easy_temperature_mask = hardwarescope::easy_cpu_package | hardwarescope::easy_gpu_core;
    Expect(settings.PinSensor(12U), "disabled EZ temperature can be pinned explicitly");
    const auto pinned_items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(pinned_items.size() == 5U && pinned_items.back().sensor_id == 12U, "pinned sensor is appended without duplicating EZ items");
    settings.osd_sensor_order_ids = {12U, 10U, 11U};
    settings.osd_sensor_order_count = 3U;
    const auto ordered_items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(ordered_items[0].sensor_id == hardwarescope::kFpsSensorId
            && ordered_items[1].sensor_id == hardwarescope::kFpsOnePercentLowSensorId
            && ordered_items[2].sensor_id == 12U && ordered_items[3].sensor_id == 10U,
        "drag ordering rearranges telemetry while FPS stays first");
    settings.fps_enabled = false;
    const auto no_fps_items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(no_fps_items.size() == 3U && std::none_of(no_fps_items.begin(), no_fps_items.end(), [](const auto& item) { return item.fps; }), "disabled FPS and 1% low are absent from OSD");
}

void TestHotspotOsd() {
    hardwarescope::SensorSnapshot snapshot{};
    snapshot.count = 1U;
    auto& sensor = snapshot.sensors[0];
    sensor.id = 0x0201'0000'0100'0003ULL;
    sensor.kind = hardwarescope::SensorKind::temperature;
    sensor.unit = hardwarescope::SensorUnit::celsius;
    sensor.available = true;
    sensor.current = 72.5;
    wcscpy_s(sensor.name.data(), sensor.name.size(), L"GPU Hot Spot temperature");
    wcscpy_s(sensor.hardware.data(), sensor.hardware.size(), L"NVIDIA GeForce RTX 5090");
    hardwarescope::AppSettings settings{};
    Expect(settings.PinSensor(sensor.id), "hotspot is pinnable without changing EZ defaults");
    const auto items = hardwarescope::BuildOsdDisplayItems(snapshot, settings);
    Expect(items.size() == 1U && items[0].text.starts_with(L"GPU Hotspot 72.5")
        && items[0].group == hardwarescope::OsdHardwareGroup::gpu, "hotspot uses compact GPU-group OSD label");
    sensor.available = false;
    Expect(hardwarescope::BuildOsdDisplayItems(snapshot, settings).empty(), "unavailable hotspot is not displayed as stale data");
}

void TestOnePercentLowMath() {
    std::array<double, 1'000U> intervals{};
    intervals.fill(10.0);
    for (std::size_t index{}; index < 10U; ++index) intervals[index] = 20.0;
    Expect(hardwarescope::CalculateOnePercentLowFps(intervals.data(), intervals.size()) == 50U,
        "1% low averages the slowest one percent of frame times");
    std::array<double, 99U> short_capture{};
    short_capture.fill(16.67);
    Expect(hardwarescope::CalculateOnePercentLowFps(short_capture.data(), short_capture.size()) == 0U,
        "1% low waits for a statistically useful frame sample");
    std::array<double, 100U> exact_boundary{};
    exact_boundary.fill(10.0);
    exact_boundary[0] = 20.0;
    Expect(hardwarescope::CalculateOnePercentLowFps(exact_boundary.data(), exact_boundary.size()) == 50U,
        "100 intervals evaluate exactly one slowest interval");
    std::array<double, 101U> rounded_tail{};
    rounded_tail.fill(10.0);
    rounded_tail[0] = 20.0;
    Expect(hardwarescope::CalculateOnePercentLowFps(rounded_tail.data(), rounded_tail.size()) == 67U,
        "101 intervals round the one-percent tail upward to two intervals");
}

void TestProcessorUsageMath() {
    const hardwarescope::ProcessorTimeSample previous{100U, 500U, 500U};
    Expect(std::abs(hardwarescope::ComputeProcessorUsage(previous, {150U, 600U, 600U}) - 75.0) < 0.001, "processor usage subtracts idle time from kernel plus user time");
    Expect(hardwarescope::ComputeProcessorUsage(previous, previous) == 0.0, "processor usage handles a zero-duration sample");
    Expect(hardwarescope::ComputeProcessorUsage(previous, {50U, 100U, 100U}) == 0.0, "processor usage rejects counter rollback");
    Expect(hardwarescope::ComputeProcessorUsage(previous, {900U, 600U, 600U}) == 0.0, "processor usage rejects impossible idle deltas");
}

void TestStorageTemperatureValidation() {
    Expect(hardwarescope::IsPlausibleStorageTemperature(45), "normal drive temperature is accepted");
    Expect(hardwarescope::IsPlausibleStorageTemperature(0), "zero Celsius remains a valid live temperature");
    Expect(!hardwarescope::IsPlausibleStorageTemperature(126), "impossible drive temperature is rejected");
    Expect(!hardwarescope::IsPlausibleStorageTemperature(static_cast<short>(0x8000)), "not-reported sentinel is rejected");
}

void TestGpuTemperatureValidation() {
    std::array<std::uint64_t, 6U> channels{};
    Expect(!hardwarescope::DecodeNvidiaHotspot(channels), "missing hotspot channels are not zero degrees");
    channels[0] = (1ULL << 30U) | (60U * 256U);
    channels[4] = (1ULL << 30U) | (72U * 256U + 128U);
    Expect(hardwarescope::DecodeNvidiaHotspot(channels) == 72.5, "hotspot is maximum valid channel with fractional precision");
    channels[1] = 0xFFFF'FFFFULL;
    channels[2] = 100U * 256U;
    channels[3] = 0x1'4000'5000ULL;
    Expect(hardwarescope::DecodeNvidiaHotspot(channels) == 72.5, "invalid flags, sentinel and oversized words are ignored");
    Expect(!hardwarescope::DecodeNvidiaHotspot(std::span{channels}.first(5U)), "truncated thermal response is rejected");
    channels.fill(0xFFFF'FFFFULL);
    Expect(!hardwarescope::DecodeNvidiaHotspot(channels), "all invalid thermal channels produce no reading");
    Expect(hardwarescope::IsPlausibleGpuTemperature(52.5), "normal GPU temperature is accepted");
    Expect(!hardwarescope::IsPlausibleGpuTemperature(126.0), "impossible GPU temperature is rejected");
    Expect(!hardwarescope::IsPlausibleGpuTemperature(std::numeric_limits<double>::quiet_NaN()), "non-finite GPU temperature is rejected");
}

void TestAmdPmLogDecoding() {
    using hardwarescope::SensorKind;
    using hardwarescope::SensorUnit;
    constexpr std::uint64_t id_base = 0x0201'0000'0000'0000ULL;
    std::array<hardwarescope::AmdPmLogSample, hardwarescope::kAmdPmLogSensorCount> samples{};
    const auto support = [&](const std::size_t index, const int value) { samples[index] = {1, value}; };
    support(8U, 41); support(9U, 62); support(27U, 79); support(10U, 45); support(11U, 47); support(24U, 49);
    support(29U, 51); support(12U, 35); support(13U, 36); support(25U, 52); support(26U, 53); support(28U, 54);
    support(32U, 55); support(42U, 37); support(43U, 38); support(50U, 81); support(51U, 76); support(74U, 29);
    support(19U, 73); support(20U, 42);
    support(1U, 2'450); support(2U, 18'000); support(3U, 1'200);
    support(14U, 1'567); support(15U, 38);
    support(21U, 1'025); support(16U, 950); support(22U, 1'350);
    support(73U, 310); support(30U, 215); support(17U, 42); support(23U, 290);

    hardwarescope::SensorSnapshot snapshot{};
    hardwarescope::DecodeAmdPmLogSensors(samples, id_base, L"AMD Radeon Test", snapshot);
    Expect(snapshot.count == 32U, "AMD PMLog decoder emits every supported validated reading");

    struct Expected final {
        std::uint64_t id;
        const wchar_t* name;
        SensorKind kind;
        SensorUnit unit;
        double current;
    };
    constexpr std::array expected{
        Expected{0x0001U, L"GPU Core temperature", SensorKind::temperature, SensorUnit::celsius, 41.0},
        Expected{0x0002U, L"GPU Memory Junction temperature", SensorKind::temperature, SensorUnit::celsius, 62.0},
        Expected{0x0003U, L"GPU Hot Spot temperature", SensorKind::temperature, SensorUnit::celsius, 79.0},
        Expected{0x0004U, L"GPU VR VDDC temperature", SensorKind::temperature, SensorUnit::celsius, 45.0},
        Expected{0x0005U, L"GPU VR Memory temperature", SensorKind::temperature, SensorUnit::celsius, 47.0},
        Expected{0x0006U, L"GPU VR SoC temperature", SensorKind::temperature, SensorUnit::celsius, 49.0},
        Expected{0x0007U, L"GPU SoC temperature", SensorKind::temperature, SensorUnit::celsius, 51.0},
        Expected{0x0008U, L"GPU Liquid temperature", SensorKind::temperature, SensorUnit::celsius, 35.0},
        Expected{0x0009U, L"GPU PLX temperature", SensorKind::temperature, SensorUnit::celsius, 36.0},
        Expected{0x000AU, L"GPU VR Memory #1 temperature", SensorKind::temperature, SensorUnit::celsius, 52.0},
        Expected{0x000BU, L"GPU VR Memory #2 temperature", SensorKind::temperature, SensorUnit::celsius, 53.0},
        Expected{0x000CU, L"GPU Graphics temperature", SensorKind::temperature, SensorUnit::celsius, 54.0},
        Expected{0x000DU, L"GPU APU CPU temperature", SensorKind::temperature, SensorUnit::celsius, 55.0},
        Expected{0x000EU, L"GPU Liquid #1 temperature", SensorKind::temperature, SensorUnit::celsius, 37.0},
        Expected{0x000FU, L"GPU Liquid #2 temperature", SensorKind::temperature, SensorUnit::celsius, 38.0},
        Expected{0x0010U, L"GPU GCD Hot Spot temperature", SensorKind::temperature, SensorUnit::celsius, 81.0},
        Expected{0x0011U, L"GPU MCD Hot Spot temperature", SensorKind::temperature, SensorUnit::celsius, 76.0},
        Expected{0x0012U, L"GPU Intake temperature", SensorKind::temperature, SensorUnit::celsius, 29.0},
        Expected{0x0100U, L"GPU Core usage", SensorKind::utilization, SensorUnit::percent, 73.0},
        Expected{0x0101U, L"GPU Memory usage", SensorKind::utilization, SensorUnit::percent, 42.0},
        Expected{0x0200U, L"GPU Core clock", SensorKind::clock, SensorUnit::megahertz, 2'450.0},
        Expected{0x0201U, L"GPU Memory clock", SensorKind::clock, SensorUnit::megahertz, 18'000.0},
        Expected{0x0202U, L"GPU SoC clock", SensorKind::clock, SensorUnit::megahertz, 1'200.0},
        Expected{0x0300U, L"GPU Fan", SensorKind::fan, SensorUnit::revolutions_per_minute, 1'567.0},
        Expected{0x0301U, L"GPU Fan speed", SensorKind::utilization, SensorUnit::percent, 38.0},
        Expected{0x0400U, L"GPU Core voltage", SensorKind::voltage, SensorUnit::volts, 1.025},
        Expected{0x0401U, L"GPU SoC voltage", SensorKind::voltage, SensorUnit::volts, 0.950},
        Expected{0x0402U, L"GPU Memory voltage", SensorKind::voltage, SensorUnit::volts, 1.350},
        Expected{0x0500U, L"GPU Board Power", SensorKind::power, SensorUnit::watts, 310.0},
        Expected{0x0501U, L"GPU Core Power", SensorKind::power, SensorUnit::watts, 215.0},
        Expected{0x0502U, L"GPU SoC Power", SensorKind::power, SensorUnit::watts, 42.0},
        Expected{0x0503U, L"GPU ASIC Power", SensorKind::power, SensorUnit::watts, 290.0}};
    for (const auto& expected_sensor : expected) {
        const auto sensor = std::find_if(snapshot.sensors.begin(), snapshot.sensors.begin() + snapshot.count, [&](const auto& candidate) {
            return candidate.id == (id_base | expected_sensor.id);
        });
        Expect(sensor != snapshot.sensors.begin() + snapshot.count, "AMD PMLog sensor keeps its stable ID");
        if (sensor == snapshot.sensors.begin() + snapshot.count) continue;
        Expect(std::wstring_view{sensor->name.data()} == expected_sensor.name, "AMD PMLog sensor keeps the vendor-accurate label");
        Expect(std::wstring_view{sensor->hardware.data()} == L"AMD Radeon Test", "AMD PMLog sensor keeps the adapter identity");
        Expect(sensor->kind == expected_sensor.kind && sensor->unit == expected_sensor.unit, "AMD PMLog sensor kind and unit are correct");
        Expect(std::abs(sensor->current - expected_sensor.current) < 0.0001, "AMD PMLog sensor scaling is correct");
    }
    for (std::uint32_t left = 0U; left < snapshot.count; ++left) {
        for (std::uint32_t right = left + 1U; right < snapshot.count; ++right) {
            Expect(snapshot.sensors[left].id != snapshot.sensors[right].id, "AMD PMLog sensor IDs are unique");
        }
    }

    hardwarescope::DecodeAmdVramSensors(4'096, 16LL * 1'024LL * 1'024LL * 1'024LL, id_base, L"AMD Radeon Test", snapshot);
    Expect(snapshot.count == 35U, "AMD VRAM decoder adds used, total, and utilization readings");
    Expect(std::abs(snapshot.sensors[32].current - 4'096.0) < 0.0001
        && std::abs(snapshot.sensors[33].current - 16'384.0) < 0.0001
        && std::abs(snapshot.sensors[34].current - 25.0) < 0.0001,
        "AMD VRAM byte-to-megabyte and utilization scaling are correct");

    std::array<hardwarescope::AmdPmLogSample, hardwarescope::kAmdPmLogSensorCount> invalid{};
    invalid[8U] = {1, 200}; invalid[19U] = {1, 101}; invalid[1U] = {1, 20'001}; invalid[14U] = {1, -1};
    invalid[21U] = {1, 5'001}; invalid[73U] = {1, 2'001};
    hardwarescope::SensorSnapshot rejected{};
    hardwarescope::DecodeAmdPmLogSensors(invalid, id_base, L"AMD Radeon Test", rejected);
    hardwarescope::DecodeAmdVramSensors(-1, 16LL * 1'024LL * 1'024LL * 1'024LL, id_base, L"AMD Radeon Test", rejected);
    hardwarescope::DecodeAmdVramSensors(17'000, 16LL * 1'024LL * 1'024LL * 1'024LL, id_base, L"AMD Radeon Test", rejected);
    Expect(rejected.count == 0U, "AMD decoder omits invalid, sentinel, and impossible readings");

    hardwarescope::SensorSnapshot bounded{};
    bounded.count = static_cast<std::uint32_t>(hardwarescope::kMaxSensors - 1U);
    hardwarescope::DecodeAmdPmLogSensors(samples, id_base, L"AMD Radeon Test", bounded);
    Expect(bounded.count == hardwarescope::kMaxSensors, "AMD decoder respects the shared snapshot capacity without overflow");
}

void TestGpuAndBoardIdentityMappings() {
    const auto bus_id = hardwarescope::FormatNvmlPciBusId(0x65U);
    Expect(std::string_view{bus_id.data()} == "0000:65:00.0", "NVML PCI bus ID uses canonical domain:bus:device.function format");
    const auto invalid_bus_id = hardwarescope::FormatNvmlPciBusId(0x100U);
    Expect(invalid_bus_id[0] == '\0', "invalid PCI bus IDs are rejected");

    Expect(hardwarescope::IsNct6687DrBoardIdentity(L"Micro-Star International Co., Ltd.", L"MAG X870 TOMAHAWK WIFI"), "MSI X870 selects the NCT6687D-R layout");
    Expect(hardwarescope::IsNct6687DrBoardIdentity(L"MSI", L"PRO Z890-A WIFI"), "short MSI identity selects the NCT6687D-R layout");
    Expect(!hardwarescope::IsNct6687DrBoardIdentity(L"ASUSTeK COMPUTER INC.", L"ROG STRIX X870-E"), "non-MSI X870 remains on the generic NCT6687D layout");
    Expect(!hardwarescope::IsNct6687DrBoardIdentity(L"Micro-Star International Co., Ltd.", L"MEG Z790 GODLIKE MAX"), "older MSI boards remain on the generic NCT6687D layout");
}

void TestDdr5TemperatureConversion() {
    Expect(std::abs(hardwarescope::ConvertDdr5TemperatureRaw(0x02D0U) - 45.0) < 0.001, "DDR5 positive temperature converts at one-sixteenth degree resolution");
    Expect(std::abs(hardwarescope::ConvertDdr5TemperatureRaw(0x1FF0U) - (-1.0)) < 0.001, "DDR5 signed temperature conversion handles below-zero values");
    Expect(hardwarescope::IsPlausibleDdr5Temperature(52.25), "normal DIMM temperature is accepted");
    Expect(!hardwarescope::IsPlausibleDdr5Temperature(512.0), "impossible DIMM temperature is rejected");
    Expect(!hardwarescope::IsPlausibleDdr5Temperature(std::numeric_limits<double>::quiet_NaN()), "non-finite DIMM temperature is rejected");
}

void TestFrameRateTracker() {
    LARGE_INTEGER frequency{};
    LARGE_INTEGER now{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    hardwarescope::FrameRateTracker tracker;
    tracker.SetSmoothingMilliseconds(500U);
    for (int frame = 0; frame <= 30; ++frame) tracker.RecordPresent(1001U, 0x1111U, static_cast<double>(frame) * (1'000.0 / 60.0), now.QuadPart, L"TestGame.exe", true);
    auto reading = tracker.Snapshot(now.QuadPart, 1001U, true);
    Expect(reading.available && reading.frames_per_second == 60U && reading.process_id == 1001U, "bounded frame tracker calculates a 60 FPS game");
    for (int frame = 0; frame <= 72; ++frame) tracker.RecordPresent(1002U, 0x2222U, static_cast<double>(frame) * (500.0 / 72.0), now.QuadPart, L"FasterGame.exe", true);
    reading = tracker.Snapshot(now.QuadPart, 0U, true);
    Expect(reading.available && reading.frames_per_second == 144U && reading.process_id == 1002U, "automatic FPS selection chooses the busiest active swap chain");
    reading = tracker.Snapshot(now.QuadPart, 1001U, true);
    Expect(reading.available && reading.process_id == 1001U, "foreground game wins over a faster background game");
    for (std::uint32_t series = 0U; series < 40U; ++series) tracker.RecordPresent(2'000U + series, series, 1.0, now.QuadPart, L"Stress.exe", true);
    Expect(tracker.ActiveSeries() <= 16U, "frame tracker keeps a fixed maximum number of swap chains");
    const auto stale = tracker.Snapshot(now.QuadPart + frequency.QuadPart * 3, 0U, true);
    Expect(!stale.available, "stale frame samples disappear instead of leaving a frozen FPS value");
}

void TestGameClassification() {
    Expect(hardwarescope::IsExcludedGameExecutable(L"chrome.exe"), "browser is excluded from game-only FPS");
    Expect(hardwarescope::IsExcludedGameExecutable(L"HardwareScopeNative.exe"), "HardwareScope cannot select itself as a game");
    Expect(!hardwarescope::IsKnownGameExecutable(L"ChatGPT.exe", L"C:\\Program Files\\ChatGPT.exe"), "desktop app is not classified as a game");
    Expect(hardwarescope::IsKnownGameExecutable(L"Example-Win64-Shipping.exe", L"D:\\Standalone\\Example-Win64-Shipping.exe"), "Unreal shipping executable is classified as a game");
    Expect(hardwarescope::IsKnownGameExecutable(L"SampleGame.exe", L"D:\\SteamLibrary\\steamapps\\common\\Sample Game\\SampleGame.exe"), "Steam library path is classified as a game");
}

void TestStartupCommand() {
    Expect(hardwarescope::BuildStartupCommand(L"C:\\Program Files\\HardwareScope\\HardwareScope.exe", false)
        == L"\"C:\\Program Files\\HardwareScope\\HardwareScope.exe\"", "startup command safely quotes a spaced executable path");
    Expect(hardwarescope::BuildStartupCommand(L"C:\\HardwareScope.exe", true)
        == L"\"C:\\HardwareScope.exe\" --minimized", "minimized startup command appends an explicit argument");
}

void TestServiceBinaryPath() {
    Expect(hardwarescope::QuoteServiceBinaryPath(L"C:\\Program Files\\HardwareScope\\HardwareScopeSensorService.exe")
        == L"\"C:\\Program Files\\HardwareScope\\HardwareScopeSensorService.exe\"", "service executable paths are quoted for the SCM");
}

void TestUiPalettes() {
    const auto dark = hardwarescope::PaletteFor(hardwarescope::Theme::dark, 0xFF5252U);
    const auto light = hardwarescope::PaletteFor(hardwarescope::Theme::light, 0xFFD93DU);
    const auto midnight = hardwarescope::PaletteFor(hardwarescope::Theme::midnight, 0x52E0D4U);
    const auto high_contrast = hardwarescope::PaletteFor(hardwarescope::Theme::dark, 0x52E0D4U, true);
    Expect(dark.background == 0x071016U && dark.text == 0xF3F8FAU, "dark palette keeps the entire app dark with readable text");
    Expect(dark.accent == 0xFF5252U, "dark palette honors the configured accent color");
    Expect(dark.selection != 0xFFFFFFU && dark.hover != 0xFFFFFFU, "dark palette never falls back to white selection or hover surfaces");
    Expect(light.background == 0xF4F7F9U && light.text == 0x17242DU, "light palette uses a readable light application surface");
    Expect(light.accent == 0xFFD93DU, "light palette honors the configured accent color");
    Expect(midnight.background == 0x000000U && midnight.header == 0x030303U && midnight.text == 0xF7F9FAU,
        "midnight palette uses pitch-black surfaces with readable text");
    Expect(high_contrast.text == 0xFFFFFFU && high_contrast.muted == 0xD4E2E9U && high_contrast.line == 0x58717EU,
        "high-contrast mode strengthens primary text, secondary text, and borders");
    Expect(hardwarescope::PaletteFor(hardwarescope::Theme::dark, 0xFF52E0D4U).accent == 0x52E0D4U, "palette strips non-RGB flag bits");
    Expect(hardwarescope::ReadableTextColor(0x52E0D4U, 0xFFFFFFU, light.text) == light.text,
        "low-contrast teal numeric text falls back to readable light-theme text");
    Expect(hardwarescope::ReadableTextColor(0x003366U, 0xFFFFFFU, light.text) == 0x003366U,
        "an already-readable configured color remains unchanged");
}

void TestGameProfiles() {
    using namespace hardwarescope;
    AppSettings source{};
    source.osd_position = OsdPosition::bottom_right;
    source.osd_layout = OsdLayout::horizontal;
    source.fps_separate_position = true;
    source.fps_osd_position = OsdPosition::top_left;
    source.pinned_sensor_ids = {42U, 43U};
    source.pinned_sensor_count = 2U;
    source.osd_graph_enabled = true;
    source.osd_graph_sensor_ids = {42U, 43U};
    source.osd_graph_sensor_count = 2U;
    source.frame_budget_guide_enabled = true;
    source.target_frames_per_second = 144U;
    const auto profile = GameOverlayProfile::Capture(L"ExampleGame.exe", source);
    AppSettings destination{};
    profile.Apply(destination);
    Expect(profile.Matches(L"examplegame.EXE") && destination.osd_position == OsdPosition::bottom_right
        && destination.osd_layout == OsdLayout::horizontal && destination.fps_separate_position
        && destination.pinned_sensor_count == 2U && destination.pinned_sensor_ids[1] == 43U
        && destination.osd_graph_enabled && destination.osd_graph_sensor_count == 2U
        && destination.frame_budget_guide_enabled && destination.target_frames_per_second == 144U,
        "a game profile round-trips its bounded overlay configuration case-insensitively");

    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles> profiles{};
    std::uint32_t count{};
    Expect(UpsertGameProfile(profiles, count, profile) && count == 1U
        && FindGameProfile(profiles, count, L"EXAMPLEGAME.exe") != nullptr,
        "a game profile can be inserted and found");
    auto replacement = profile;
    replacement.osd_position = OsdPosition::bottom_left;
    Expect(UpsertGameProfile(profiles, count, replacement) && count == 1U
        && profiles[0].osd_position == OsdPosition::bottom_left,
        "saving the same game updates rather than duplicates its profile");
    Expect(RemoveGameProfile(profiles, count, L"examplegame.exe") && count == 0U,
        "a game profile can be removed");
    for (std::size_t index{}; index < profiles.size(); ++index) {
        const auto name = L"Game" + std::to_wstring(index) + L".exe";
        Expect(UpsertGameProfile(profiles, count, GameOverlayProfile::Capture(name.c_str(), source)),
            "each bounded game-profile slot can be populated");
    }
    Expect(!UpsertGameProfile(profiles, count, GameOverlayProfile::Capture(L"Overflow.exe", source))
        && count == profiles.size(), "a seventeenth game profile is rejected without overwriting an existing record");
    profiles = {};
    count = 0U;

    Expect(UpsertGameProfile(profiles, count, replacement), "a profile can be restored for persistence testing");
    const auto profile_path = std::filesystem::temp_directory_path()
        / (L"HardwareScopeProfilesTest-" + std::to_wstring(GetCurrentProcessId()) + L".bin");
    GameProfileStore store{profile_path};
    std::array<GameOverlayProfile, GameProfileStore::kMaximumProfiles> loaded{};
    std::uint32_t loaded_count{};
    Expect(store.Save(profiles, count) && store.Load(loaded, loaded_count)
        && loaded_count == 1U && loaded[0].Matches(L"ExampleGame.exe")
        && loaded[0].osd_position == OsdPosition::bottom_left
        && loaded[0].pinned_sensor_ids[1] == 43U
        && loaded[0].frame_budget_guide_enabled && loaded[0].target_frames_per_second == 144U,
        "the versioned game-profile store persists validated fixed-width records");
    // v1 already reserved exactly three bytes. A legacy zero-reserved record
    // must retain its preset and receive conservative guide defaults.
    #pragma pack(push, 1)
    struct LegacyDiskProfile final {
        std::array<wchar_t, 64U> application{};
        std::uint8_t osd_position{};
        std::uint8_t osd_layout{};
        std::uint8_t fps_separate_position{};
        std::uint8_t fps_osd_position{};
        std::uint8_t graph_enabled{};
        std::array<std::uint8_t, 3U> reserved{};
        std::array<std::uint64_t, AppSettings::kMaximumPinnedSensors> pinned_sensor_ids{};
        std::uint32_t pinned_sensor_count{};
        std::array<std::uint64_t, AppSettings::kMaximumGraphSensors> graph_sensor_ids{};
        std::uint32_t graph_sensor_count{};
    };
    #pragma pack(pop)
    struct LegacyHeader final {
        std::uint32_t magic{0x46505348U};
        std::uint32_t version{1U};
        std::uint32_t record_size{sizeof(LegacyDiskProfile)};
        std::uint32_t count{1U};
    };
    {
        LegacyDiskProfile legacy{};
        static_cast<void>(wcscpy_s(legacy.application.data(), legacy.application.size(), L"Legacy.exe"));
        legacy.osd_position = static_cast<std::uint8_t>(OsdPosition::bottom_right);
        std::ofstream legacy_stream(profile_path, std::ios::binary | std::ios::trunc);
        const LegacyHeader header{};
        legacy_stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
        legacy_stream.write(reinterpret_cast<const char*>(&legacy), sizeof(legacy));
    }
    loaded = {};
    loaded_count = 0U;
    Expect(store.Load(loaded, loaded_count) && loaded_count == 1U
            && loaded[0].Matches(L"Legacy.exe") && !loaded[0].frame_budget_guide_enabled
            && loaded[0].target_frames_per_second == 60U,
        "a legacy zero-reserved v1 preset migrates without losing its configuration");
    {
        std::ofstream corrupt(profile_path, std::ios::binary | std::ios::trunc);
        corrupt << "not a HardwareScope profile";
    }
    loaded_count = 99U;
    Expect(!store.Load(loaded, loaded_count) && loaded_count == 0U,
        "a corrupt or truncated game-profile header is rejected without partial state");
    std::error_code profile_error;
    std::filesystem::remove(profile_path, profile_error);
}

void TestSessionRecorder() {
    using namespace hardwarescope;
    const auto directory = std::filesystem::temp_directory_path()
        / (L"HardwareScopeRecorderTest-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    SessionRecorder recorder;
    SessionRecordingOptions options{};
    options.include_frame_samples = true;
    options.target_frames_per_second = 144U;
    options.process_id = 77U;
    static_cast<void>(wcscpy_s(options.application.data(), options.application.size(), L"ExampleGame.exe"));
    Expect(recorder.Start(directory, options), "a bounded diagnostic session starts in an explicit directory");
    SensorSnapshot snapshot{};
    snapshot.sequence = 1U;
    snapshot.count = 1U;
    snapshot.sensors[0].id = 42U;
    snapshot.sensors[0].available = true;
    snapshot.sensors[0].unit = SensorUnit::celsius;
    snapshot.sensors[0].current = 55.5;
    snapshot.sensors[0].minimum = 50.0;
    snapshot.sensors[0].maximum = 60.0;
    static_cast<void>(wcscpy_s(snapshot.sensors[0].name.data(), snapshot.sensors[0].name.size(), L"GPU \"Core\""));
    static_cast<void>(wcscpy_s(snapshot.sensors[0].hardware.data(), snapshot.sensors[0].hardware.size(), L"Example GPU"));
    FrameSampleBatch frames{};
    frames.count = 1U;
    frames.qpc_frequency = 10'000'000U;
    frames.producer_instance = 123U;
    frames.samples[0].sequence = 1U;
    frames.samples[0].interval_end_qpc = 50'000U;
    frames.samples[0].duration_nanoseconds = 6'944'444U;
    frames.samples[0].segment_generation = 3U;
    frames.samples[0].process_id = 77U;
    frames.statistics.channel_available = true;
    frames.statistics.capture_active = true;
    frames.statistics.recent_presents = true;
    frames.statistics.low_ready = true;
    frames.statistics.process_id = 77U;
    frames.statistics.segment_generation = 3U;
    frames.statistics.last_sample_sequence = 1U;
    frames.statistics.low_last_sample_sequence = 1U;
    frames.statistics.evaluation_qpc = 50'000U;
    frames.statistics.low_evaluation_qpc = 50'000U;
    frames.statistics.low_interval_count = 1U;
    frames.statistics.low_coverage_milliseconds = 7U;
    frames.statistics.requested_window_milliseconds = 60'000U;
    frames.statistics.achieved_coverage_milliseconds = 7U;
    recorder.Submit(snapshot, &frames);
    recorder.Stop();
    std::filesystem::path path;
    std::uintmax_t size{};
    for (int attempt{}; attempt < 100; ++attempt) {
        path = recorder.LastPath();
        if (!path.empty() && std::filesystem::exists(path, error)) {
            size = std::filesystem::file_size(path, error);
            if (!error && !recorder.Recording() && size > 0U) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    std::ifstream stream(path, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    const auto frame_path = recorder.LastFramePath();
    const auto metadata_path = recorder.LastMetadataPath();
    std::ifstream frame_stream(frame_path, std::ios::binary);
    const std::string frame_contents{
        std::istreambuf_iterator<char>{frame_stream}, std::istreambuf_iterator<char>{}};
    std::ifstream metadata_stream(metadata_path, std::ios::binary);
    const std::string metadata_contents{
        std::istreambuf_iterator<char>{metadata_stream}, std::istreambuf_iterator<char>{}};
    Expect(!recorder.Recording() && contents.find("elapsed_ms,sensor_id") == 0U
        && contents.find("GPU \"\"Core\"\"") != std::string::npos
        && contents.find(",42,") != std::string::npos,
        "the background recorder drains, flushes and closes a bounded escaped CSV session");
    const auto record_columns = [&](const std::string_view prefix) {
        const auto position = frame_contents.find(std::string{"\n"} + std::string{prefix});
        if (position == std::string::npos) return std::size_t{};
        const auto end = frame_contents.find('\n', position + 1U);
        return 1U + static_cast<std::size_t>(std::count(
            frame_contents.begin() + static_cast<std::ptrdiff_t>(position + 1U),
            end == std::string::npos ? frame_contents.end()
                                     : frame_contents.begin() + static_cast<std::ptrdiff_t>(end),
            ','));
    };
    Expect(frame_contents.find("record_type,elapsed_ms") == 0U
            && record_columns("F,") == 28U
            && record_columns("E,") == 28U
            && metadata_contents.find("format=HardwareScope.Session.v2") != std::string::npos
            && metadata_contents.find("pre_recording_context=not_recorded") != std::string::npos,
        "optional frame recording keeps exact 28-column rows, QPC identity and replay metadata");

    const auto first_path = path;
    Expect(recorder.Start(directory, options), "the same recorder can start a second independent session");
    frames.samples[0].sequence = 1U;
    recorder.Submit(snapshot, &frames);
    recorder.Stop();
    for (int attempt{}; attempt < 100 && recorder.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    const auto second_path = recorder.LastPath();
    std::ifstream second_metadata_stream(recorder.LastMetadataPath(), std::ios::binary);
    const std::string second_metadata{
        std::istreambuf_iterator<char>{second_metadata_stream}, std::istreambuf_iterator<char>{}};
    Expect(second_path != first_path && second_metadata.find("recorded_frames=1\n") != std::string::npos,
        "rapid successive sessions use unique files and reset frame/replay counters");

    SessionRecorder duration_limited{{64U * 1024U, 40U}};
    Expect(duration_limited.Start(directory), "duration-limited recorder starts without requiring a sample");
    for (int attempt{}; attempt < 100 && duration_limited.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    std::ifstream duration_metadata_stream(duration_limited.LastMetadataPath(), std::ios::binary);
    const std::string duration_metadata{
        std::istreambuf_iterator<char>{duration_metadata_stream}, std::istreambuf_iterator<char>{}};
    Expect(!duration_limited.Recording()
            && duration_metadata.find("stop_reason=duration_limit") != std::string::npos,
        "wall-clock duration cap closes and finalizes even when no snapshots arrive");

    SessionRecorder byte_limited{{4'096U, 60'000U}};
    Expect(byte_limited.Start(directory), "minimum supported byte-limited session starts");
    SensorSnapshot large{};
    large.count = static_cast<std::uint32_t>(large.sensors.size());
    for (std::uint32_t index{}; index < large.count; ++index) {
        large.sensors[index].id = index + 1U;
        large.sensors[index].available = true;
        large.sensors[index].unit = SensorUnit::celsius;
        static_cast<void>(wcscpy_s(large.sensors[index].name.data(), large.sensors[index].name.size(), L"Long diagnostic sensor name"));
        static_cast<void>(wcscpy_s(large.sensors[index].hardware.data(), large.sensors[index].hardware.size(), L"Long diagnostic hardware name"));
    }
    byte_limited.Submit(large);
    for (int attempt{}; attempt < 100 && byte_limited.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    const auto bounded_sensor = byte_limited.LastPath();
    const auto bounded_metadata = byte_limited.LastMetadataPath();
    const auto aggregate_size = std::filesystem::file_size(bounded_sensor, error)
        + std::filesystem::file_size(bounded_metadata, error);
    std::ifstream byte_metadata_stream(bounded_metadata, std::ios::binary);
    const std::string byte_metadata{
        std::istreambuf_iterator<char>{byte_metadata_stream}, std::istreambuf_iterator<char>{}};
    Expect(!byte_limited.Recording() && aggregate_size <= 4'096U
            && byte_metadata.find("stop_reason=byte_limit") != std::string::npos,
        "byte cap includes headers and bounded final metadata and reports its stop reason");

    SessionRecorder rejected;
    Expect(!rejected.Start({}) && !rejected.Recording() && rejected.LastPath().empty(),
        "a recording request without a destination is rejected without stale state");
    SessionRecorder too_small{{1'024U, 100U}};
    Expect(!too_small.Start(directory), "a cap too small for compatible headers and final metadata is rejected");

    const auto blocked_directory = directory / L"not-a-directory";
    {
        std::ofstream blocker(blocked_directory, std::ios::binary | std::ios::trunc);
        blocker << "file blocks directory creation";
    }
    SessionRecorder pending_failure;
    Expect(pending_failure.Start(blocked_directory),
        "an asynchronous recorder open failure is accepted for background processing");
    for (int attempt{}; attempt < 100 && pending_failure.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    const bool restarted_before_acknowledgement = pending_failure.Start(directory);
    Expect(restarted_before_acknowledgement && pending_failure.TakeFailure(),
        "restarting the recorder cannot erase an unacknowledged prior failure");
    pending_failure.Stop();
    for (int attempt{}; attempt < 100 && pending_failure.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});

    SessionRecorder reconnect_recorder;
    auto reconnect_store = std::make_unique<FrameSampleStore>();
    std::uint64_t reconnect_sample_cursor{}, reconnect_loss_cursor{};
    Expect(reconnect_recorder.Start(directory, options),
        "same-producer reconnect recorder regression starts");
    auto reconnect_batch = std::make_unique<FrameSampleBatch>();
    reconnect_batch->producer_instance = 900U;
    reconnect_batch->producer_changed = true;
    reconnect_batch->qpc_frequency = 10'000'000U;
    reconnect_batch->count = 3U;
    reconnect_batch->statistics.channel_available = true;
    reconnect_batch->statistics.process_id = 77U;
    reconnect_batch->statistics.segment_generation = 1U;
    reconnect_batch->statistics.low_ready = true;
    reconnect_batch->statistics.low_interval_count = 3U;
    reconnect_batch->statistics.low_last_sample_sequence = 3U;
    for (std::size_t index{}; index < reconnect_batch->count; ++index) {
        reconnect_batch->samples[index].sequence = index + 1U;
        reconnect_batch->samples[index].process_id = 77U;
        reconnect_batch->samples[index].segment_generation = 1U;
        reconnect_batch->samples[index].interval_end_qpc = 1'000U + index;
    }
    reconnect_store->Publish(*reconnect_batch);
    auto reconnect_drain = std::make_unique<FrameSampleBatch>();
    reconnect_store->ReadSince(reconnect_sample_cursor, reconnect_loss_cursor, *reconnect_drain);
    snapshot.sequence = 2U;
    reconnect_recorder.Submit(snapshot, reconnect_drain.get());
    reconnect_batch->producer_changed = true; // emulate the pre-fix bridge replay announcement
    reconnect_batch->count = 4U;
    reconnect_batch->samples[3] = reconnect_batch->samples[2];
    reconnect_batch->samples[3].sequence = 4U;
    reconnect_batch->samples[3].interval_end_qpc = 1'004U;
    reconnect_batch->statistics.low_interval_count = 4U;
    reconnect_batch->statistics.low_last_sample_sequence = 4U;
    reconnect_store->Publish(*reconnect_batch);
    reconnect_store->ReadSince(reconnect_sample_cursor, reconnect_loss_cursor, *reconnect_drain);
    snapshot.sequence = 3U;
    reconnect_recorder.Submit(snapshot, reconnect_drain.get());
    reconnect_recorder.Stop();
    for (int attempt{}; attempt < 100 && reconnect_recorder.Recording(); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    std::ifstream reconnect_stream(reconnect_recorder.LastFramePath(), std::ios::binary);
    const std::string reconnect_contents{
        std::istreambuf_iterator<char>{reconnect_stream}, std::istreambuf_iterator<char>{}};
    std::size_t recorded_frame_rows{};
    for (auto position = reconnect_contents.find("\nF,"); position != std::string::npos;
         position = reconnect_contents.find("\nF,", position + 1U)) ++recorded_frame_rows;
    Expect(recorded_frame_rows == 4U
            && reconnect_contents.find("\nE,") != std::string::npos
            && reconnect_contents.rfind(",1\n") != std::string::npos,
        "a recording spanning same-producer reconnect writes no duplicate frames and remains replay-ready");
    std::filesystem::remove_all(directory, error);
}

void TestSensorViewModel() {
    hardwarescope::SensorSnapshot snapshot{};
    snapshot.count = 5U;
    const auto sensor = [](const std::uint64_t id, const hardwarescope::SensorKind kind, const wchar_t* const name, const wchar_t* const hardware) {
        hardwarescope::SensorValue value{};
        value.id = id;
        value.kind = kind;
        value.available = true;
        static_cast<void>(wcscpy_s(value.name.data(), value.name.size(), name));
        static_cast<void>(wcscpy_s(value.hardware.data(), value.hardware.size(), hardware));
        return value;
    };
    snapshot.sensors[0] = sensor(0x0100'0000'0000'0001ULL, hardwarescope::SensorKind::temperature, L"Core (Tctl/Tdie)", L"Ryzen CPU");
    snapshot.sensors[1] = sensor(0x0100'0000'0000'1000ULL, hardwarescope::SensorKind::utilization, L"CPU Total", L"Ryzen CPU");
    snapshot.sensors[2] = sensor(0x0200'0000'0000'0001ULL, hardwarescope::SensorKind::temperature, L"GPU Core temperature", L"GeForce GPU");
    snapshot.sensors[3] = sensor(0x0300'0000'0000'0001ULL, hardwarescope::SensorKind::temperature, L"Drive composite temperature", L"NVMe SSD");
    snapshot.sensors[4] = sensor(0x0400'0000'0000'1000ULL, hardwarescope::SensorKind::utilization, L"Physical Memory Usage", L"System memory");

    const auto expanded = hardwarescope::BuildSensorView(snapshot, 0U, L"");
    Expect(expanded.count == 10U, "organized sensor view adds one collapsible header for each populated section");
    const auto cpu_temperature_bit = 1U << static_cast<std::uint32_t>(hardwarescope::SensorSection::cpu_temperatures);
    const auto collapsed = hardwarescope::BuildSensorView(snapshot, cpu_temperature_bit, L"");
    Expect(collapsed.count == 9U && collapsed.rows[0].is_section, "collapsed section hides only its sensors");
    const auto filtered = hardwarescope::BuildSensorView(snapshot, 0xFFFFFFFFU, L"geforce");
    Expect(filtered.count == 2U && filtered.rows[0].is_section && !filtered.rows[1].is_section && filtered.rows[1].sensor_index == 2U,
        "search filters names and hardware case-insensitively and temporarily expands matches");

    hardwarescope::AppSettings favorites{};
    favorites.favorites_initialized = true;
    Expect(favorites.AddFavorite(snapshot.sensors[0].id) && favorites.AddFavorite(snapshot.sensors[2].id), "sensors can be added to Favorites");
    const auto favorites_view = hardwarescope::BuildSensorView(snapshot, 0U, L"", false, &favorites);
    Expect(favorites_view.count == 4U
            && favorites_view.rows[0].is_section
            && favorites_view.rows[1].sensor_index == 0U
            && favorites_view.rows[2].is_section
            && favorites_view.rows[3].sensor_index == 2U,
        "Favorites view keeps section organization while hiding unstarred sensors");
    Expect(favorites.RemoveFavorite(snapshot.sensors[0].id), "a default CPU favorite can be removed");
    const auto without_cpu_favorite = hardwarescope::BuildSensorView(snapshot, 0U, L"", true, &favorites);
    Expect(without_cpu_favorite.count == 2U
            && without_cpu_favorite.rows[0].section == hardwarescope::SensorSection::graphics,
        "removing a CPU favorite does not create a false unavailable-temperature placeholder");
    favorites.favorites_only = false;
    const auto all_view = hardwarescope::BuildSensorView(snapshot, 0U, L"", false, &favorites);
    Expect(all_view.count == expanded.count, "turning off Favorites restores the complete sensor list");

    hardwarescope::AppSettings defaults{};
    Expect(hardwarescope::InitializeDefaultFavorites(snapshot, defaults), "first sensor snapshot initializes recommended Favorites");
    Expect(!defaults.favorites_initialized && defaults.favorite_sensor_count == 2U
            && defaults.IsFavorite(snapshot.sensors[0].id)
            && defaults.IsFavorite(snapshot.sensors[2].id),
        "available CPU/GPU defaults are added while missing memory temperature stays pending");
    Expect(!hardwarescope::InitializeDefaultFavorites(snapshot, defaults), "recommended Favorites initialize only once");

    hardwarescope::SensorSnapshot missing_cpu_temperature{};
    missing_cpu_temperature.count = 1U;
    missing_cpu_temperature.sensors[0] = sensor(0x0100'0000'0000'1000ULL, hardwarescope::SensorKind::utilization, L"CPU Total", L"Ryzen CPU");
    const auto with_cpu_status = hardwarescope::BuildSensorView(missing_cpu_temperature, 0U, L"", true);
    Expect(with_cpu_status.count == 4U
            && with_cpu_status.rows[0].is_section
            && with_cpu_status.rows[1].is_placeholder
            && with_cpu_status.rows[2].is_section,
        "main sensor view keeps CPU temperatures first and explains a missing privileged reading");
}

void TestUpdateManifestAndVerification() {
    constexpr std::string_view valid_manifest = R"({
        "version": "2.0.1",
        "channel": "stable",
        "installer": "https://github.com/Cero-SC/HardwareScope/releases/download/v2.0.1/HardwareScope-Setup-2.0.1-x64.exe",
        "sha256": "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
        "size": 3
    })";
    const auto manifest = hardwarescope::ParseUpdateManifest(valid_manifest);
    Expect(manifest.has_value() && manifest->version == hardwarescope::SemanticVersion{2U, 0U, 1U}, "stable updater manifest parses an exact semantic version");
    Expect(manifest.has_value() && manifest->installer_size == 3U, "updater manifest retains the verified installer size");
    const auto replace = [valid_manifest](const std::string_view from, const std::string_view to) {
        auto text = std::string{valid_manifest};
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    const auto nested = hardwarescope::ParseUpdateManifest(std::string{valid_manifest}.insert(1,
        R"("previous":{"version":"1.0.0","size":999},"metadata":[{"version":"0.0.0"}],)"));
    Expect(nested && nested->version == hardwarescope::SemanticVersion{2U, 0U, 1U} && nested->installer_size == 3U,
        "nested fields and unknown metadata cannot shadow top-level update fields");
    Expect(hardwarescope::ParseUpdateManifest(replace("stable", R"(st\u0061ble)")).has_value(), "valid JSON Unicode escapes decode before schema validation");
    Expect(hardwarescope::ParseUpdateManifest(replace("https://", R"(https:\/\/)")).has_value(), "valid escaped URL slashes are accepted");
    Expect(hardwarescope::ParseUpdateManifest(replace(R"("version")", R"("ver\u0073ion")")).has_value(), "escaped top-level key is decoded");
    Expect(!hardwarescope::ParseUpdateManifest(replace(R"("version": "2.0.1")", R"("previous":{"version":"2.0.1"})")), "nested-only required field is rejected");
    for (const auto* value : {"null", "true", "5", "{}", "[]"}) {
        Expect(!hardwarescope::ParseUpdateManifest(replace(R"("2.0.1")", value)), "version must be a top-level string");
    }
    for (const auto* value : {"3.5", "3e1", "-3", "0", "03", "3junk", "true", "null", "\"3\"", "[]", "{}", "536870913", "18446744073709551616"}) {
        Expect(!hardwarescope::ParseUpdateManifest(replace(R"("size": 3)", std::string{R"("size": )"} + value)), "size requires a bounded positive JSON integer, not a digit prefix");
    }
    for (const auto* prefix : {R"("version":"1.0.0",)", R"("ver\u0073ion":"1.0.0",)", R"("size":5,)"}) {
        Expect(!hardwarescope::ParseUpdateManifest(std::string{valid_manifest}.insert(1, prefix)), "duplicate decoded manifest keys are rejected");
    }
    Expect(!hardwarescope::ParseUpdateManifest(std::string{valid_manifest} + "garbage"), "trailing junk is rejected");
    Expect(!hardwarescope::ParseUpdateManifest(std::string{valid_manifest} + "{}"), "multiple JSON documents are rejected");
    Expect(!hardwarescope::ParseUpdateManifest("[" + std::string{valid_manifest} + "]"), "root must be an object");
    Expect(!hardwarescope::ParseUpdateManifest(replace("stable", R"(sta\qble)")), "invalid JSON escapes are rejected");
    Expect(!hardwarescope::ParseUpdateManifest(replace("https://", R"(https://\u0000)")), "embedded NUL in installer URL is rejected");
    Expect(!hardwarescope::ParseUpdateManifest(replace("stable", std::string(1, static_cast<char>(0xff)))), "invalid UTF-8 is rejected");
    Expect(!hardwarescope::ParseUpdateManifest(std::string{valid_manifest}.insert(1, "\"extra\":" + std::string(40, '[') + "0" + std::string(40, ']') + ",")), "excessive nesting is rejected");
    Expect(!hardwarescope::ParseUpdateManifest(std::string(65537, ' ')), "manifest input cap is enforced");
    Expect(hardwarescope::ParseSemanticVersion("v2.1.0") > hardwarescope::ParseSemanticVersion("2.0.9"), "semantic version comparison is numeric");
    Expect(!hardwarescope::ParseUpdateManifest(std::string{valid_manifest}.replace(valid_manifest.find("stable"), 6U, "beta  ")), "non-stable updater channels are rejected");
    Expect(hardwarescope::IsTrustedInstallerUrl(L"https://github.com/Aydren1/HardwareScope/releases/download/v2.0.4/HardwareScope-Setup-2.0.4-x64.exe"),
        "updater accepts the pre-rename release path during the compatibility migration");
    Expect(!hardwarescope::IsTrustedInstallerUrl(L"https://example.com/HardwareScope.exe"), "updater rejects installers outside the official GitHub release path");
    Expect(!hardwarescope::IsTrustedInstallerUrl(L"https://github.com/Cero-SC/HardwareScope-malware/releases/download/v2.0.4/HardwareScope.exe"),
        "updater rejects lookalike repository paths");

    const auto path = std::filesystem::temp_directory_path() / (L"HardwareScopeNativeHash-" + std::to_wstring(GetCurrentProcessId()) + L".bin");
    {
        std::ofstream stream{path, std::ios::binary | std::ios::trunc};
        stream << "abc";
    }
    Expect(hardwarescope::VerifyFileSha256(path, 3U, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"), "download verifier accepts the exact byte size and SHA-256");
    Expect(!hardwarescope::VerifyFileSha256(path, 4U, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"), "download verifier rejects a size mismatch before installation");
    Expect(!hardwarescope::VerifyFileSha256(path, 3U, "AA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"), "download verifier rejects a checksum mismatch");
    std::error_code error;
    static_cast<void>(std::filesystem::remove(path, error));
}

void TestLegacySettingsMigration() {
    constexpr std::string_view legacy = R"({
      "OsdCorner": "Top right",
      "Theme": "Light",
      "TextColor": "Orange",
      "RefreshSeconds": 0.25,
      "OsdOpacity": 0.75,
      "OsdScale": 1.5,
      "OsdLayout": "Horizontal",
      "OsdSpacing": "Tight",
      "FpsCounterEnabled": true,
      "FpsGameOnly": true,
      "FpsColor": "Yellow",
      "FpsOsdScale": 2,
      "FpsRefreshMilliseconds": 50,
      "FpsSmoothingMilliseconds": 750,
      "StartWithWindows": true,
      "StartMinimized": true,
      "MinimizeToTray": true,
      "ShowOsd": true,
      "AutomaticUpdates": false,
      "01|CPU temperatures": true,
      "02|CPU usage": false,
      "05|Graphics": true
    })";
    hardwarescope::AppSettings migrated{};
    Expect(hardwarescope::MigrateLegacySettingsJson(legacy, migrated), "1.x JSON settings are recognized for one-time migration");
    Expect(migrated.theme == hardwarescope::Theme::light && migrated.text_color_rgb == 0xFF9F43U, "legacy theme and accent migrate");
    Expect(migrated.refresh_interval_ms == 250U && migrated.osd_position == hardwarescope::OsdPosition::top_right, "legacy refresh and OSD corner migrate");
    Expect(migrated.osd_layout == hardwarescope::OsdLayout::horizontal && migrated.osd_opacity_percent == 75U && migrated.osd_scale_percent == 150U && migrated.osd_spacing_px == 2U, "legacy OSD layout controls migrate");
    Expect(migrated.fps_color_rgb == 0xFFD93DU && migrated.fps_scale_percent == 200U && migrated.fps_refresh_interval_ms == 50U && migrated.fps_smoothing_interval_ms == 750U, "legacy independent FPS controls migrate");
    const auto cpu_usage_bit = 1U << static_cast<std::uint32_t>(hardwarescope::SensorSection::cpu_usage);
    Expect((migrated.collapsed_sections & cpu_usage_bit) != 0U, "legacy collapsed sensor sections migrate");
    Expect(migrated.start_with_windows && migrated.start_minimized && !migrated.automatic_updates, "legacy startup and update preferences migrate");
    Expect(!hardwarescope::MigrateLegacySettingsJson("{}", migrated), "unrecognized JSON is never mistaken for HardwareScope settings");
}

void TestSensorExplanations() {
    Expect(std::wstring_view{hardwarescope::ColumnExplanation(hardwarescope::TableColumn::osd)}.find(L"On-Screen Display") != std::wstring_view::npos,
        "OSD column tooltip expands the abbreviation");
    hardwarescope::SensorValue cpu{};
    cpu.kind = hardwarescope::SensorKind::temperature;
    static_cast<void>(wcscpy_s(cpu.name.data(), cpu.name.size(), L"Core (Tctl/Tdie)"));
    Expect(hardwarescope::SensorExplanation(cpu).find(L"thermal management") != std::wstring::npos, "CPU Tctl/Tdie receives a specific plain-language explanation");
    hardwarescope::SensorValue memory{};
    memory.kind = hardwarescope::SensorKind::temperature;
    static_cast<void>(wcscpy_s(memory.name.data(), memory.name.size(), L"GPU Memory Junction temperature"));
    Expect(hardwarescope::SensorExplanation(memory).find(L"memory chips") != std::wstring::npos, "GPU memory junction receives a specific explanation");
    hardwarescope::SensorValue usage{};
    usage.kind = hardwarescope::SensorKind::utilization;
    static_cast<void>(wcscpy_s(usage.name.data(), usage.name.size(), L"CPU Core #1"));
    Expect(hardwarescope::SensorExplanation(usage).find(L"percentage") != std::wstring::npos, "unrecognized utilization sensors receive a useful generic explanation");
}

void TestMonitoringControl() {
    const auto name = L"\\\\.\\pipe\\HardwareScope.ControlTest." + std::to_wstring(GetCurrentProcessId());
    const auto server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1U, 64U, 64U, 0U, nullptr);
    Expect(server != INVALID_HANDLE_VALUE, "create isolated control test pipe");
    if (server == INVALID_HANDLE_VALUE) return;
    std::array<wchar_t, 32'768U> path{};
    GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    HANDLE pending{};
    DWORD value{};
    Expect(!hardwarescope::ReadMonitoringControl(pending, name.c_str(), L"C:\\unexpected.exe", &value, sizeof(value))
        && pending == nullptr, "reject pipe owned by an unexpected executable");
    DisconnectNamedPipe(server);
    ConnectNamedPipe(server, nullptr);
    const auto start = std::chrono::steady_clock::now();
    for (int index = 0; index < 100; ++index) {
        Expect(!hardwarescope::ReadMonitoringControl(pending, name.c_str(), path.data(), &value, sizeof(value)),
            "empty control pipe returns without blocking");
    }
    Expect(std::chrono::steady_clock::now() - start < std::chrono::seconds{1}, "stalled sender cannot stall the sensor service");
    Expect(pending != nullptr, "retain nonblocking connection until next poll");
    if (pending == nullptr) std::cerr << "Control connection error: " << GetLastError() << '\n';
    ConnectNamedPipe(server, nullptr);
    const DWORD expected = 750U;
    DWORD written{};
    Expect(WriteFile(server, &expected, sizeof(expected), &written, nullptr) != FALSE, "queue control message");
    Expect(hardwarescope::ReadMonitoringControl(pending, name.c_str(), path.data(), &value, sizeof(value))
        && value == expected && pending == nullptr, "deliver queued polling settings and close endpoint");
    DisconnectNamedPipe(server);
    ConnectNamedPipe(server, nullptr);
    Expect(!hardwarescope::ReadMonitoringControl(pending, name.c_str(), path.data(), &value, sizeof(value)), "reconnect without waiting");
    ConnectNamedPipe(server, nullptr);
    const WORD malformed = 42U;
    WriteFile(server, &malformed, sizeof(malformed), &written, nullptr);
    Expect(!hardwarescope::ReadMonitoringControl(pending, name.c_str(), path.data(), &value, sizeof(value))
        && pending == nullptr, "reject truncated control message");
    if (pending != nullptr) CloseHandle(pending);
    CloseHandle(server);
}

void TestVerifiedFileLock() {
    const auto directory = std::filesystem::temp_directory_path() / (L"HardwareScope-lock-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directory(directory);
    const auto path = directory / L"installer.bin";
    { std::ofstream file(path, std::ios::binary); file << "abc"; }
    hardwarescope::VerifiedFile file;
    Expect(file.Open(path, 3U, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"), "lock exact verified update bytes");
    const auto writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0U, nullptr);
    Expect(writer == INVALID_HANDLE_VALUE, "verified installer cannot be overwritten before launch");
    if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
    Expect(!DeleteFileW(path.c_str()), "verified installer cannot be removed before launch");
    auto moved = path; moved += L".moved";
    Expect(!MoveFileExW(path.c_str(), moved.c_str(), MOVEFILE_REPLACE_EXISTING), "verified installer cannot be swapped by rename");
    auto moved_directory = directory; moved_directory += L".moved";
    Expect(!MoveFileExW(directory.c_str(), moved_directory.c_str(), 0U), "verified installer's staging directory cannot be swapped");
    file.Close();
    Expect(DeleteFileW(path.c_str()) != FALSE, "verification lock released for cleanup");
    std::error_code ignored;
    std::filesystem::remove(moved, ignored);
    std::filesystem::remove(directory, ignored);
}

void TestRepairRegressions() {
    using namespace hardwarescope;
    Expect(SensorProviderTestAccess::FailedRefreshDropsCache(), "repeated failed provider refreshes discard cache and fail closed");
    AmdZenTemperatures cpu{};
    cpu.package_celsius = 60.0;
    cpu.ccd_count = 1U;
    cpu.ccd_celsius[1] = 55.0;
    SensorSnapshot snapshot{};
    AppendAmdZenTemperatures(snapshot, cpu, L"Test CPU");
    Expect(snapshot.count == 2U && snapshot.sensors[1].id == 0x0100'0000'0000'0101ULL
        && std::wstring_view{snapshot.sensors[1].name.data()} == L"CCD2 (Tdie)", "sparse physical CCD2 keeps identity");

    PresentMonCsvStream csv;
    Expect(!csv.Consume("Application,ProcessID,SwapChainAddress,MsBetweenPresents", 42U, 100U), "FPS header is not a sample");
    auto sample = csv.Consume("\"Game, name.exe\",42,0xA,10", 42U, 110U);
    Expect(sample && sample->new_stream && sample->milliseconds == 10.0, "quoted CSV and first stream parse without allocation");
    Expect(!csv.Consume("Game,42,0xB,5", 42U, 120U), "different swap chain cannot enter selected stream");
    Expect(!csv.Consume("Game,43,0xA,10", 42U, 130U), "wrong process is rejected");
    Expect(!csv.Consume("Game,42,0xB,61000", 42U, 140U), "idle background swap chain is ignored without resetting selected history");
    sample = csv.Consume("Game,42,0xA,1500", 42U, 1610U);
    Expect(sample && sample->milliseconds == 1500.0 && !sample->new_stream, "valid 1500ms hitch is retained");
    Expect(!csv.Consume("Game,42,0xA,nan", 42U, 1620U), "nonfinite interval is rejected");
    Expect(!csv.Consume("Game,42", 42U, 1630U), "short CSV row is rejected");
    Expect(!csv.Consume("Game,42,0xA,61000", 42U, 1640U), "history-length discontinuity is not a frame");
    sample = csv.Consume("Game,42,0xA,10", 42U, 1650U);
    Expect(sample && sample->new_stream, "discontinuity resets statistics on recovery");
    sample = csv.Consume("Game,42,0xB,5", 42U, 5000U);
    Expect(sample && sample->new_stream, "ceased stream switches with fresh statistics");

    AppSettings graph_settings;
    graph_settings.osd_graph_sensor_ids = {1, 2, 0, 0}; graph_settings.osd_graph_sensor_count = 2;
    graph_settings.osd_graph_history_seconds = 5; graph_settings.osd_graph_refresh_interval_ms = 100;
    const auto graph_storage = std::make_unique<GraphHistory>();
    auto& graph = *graph_storage;
    graph.Configure(graph_settings);
    ResetSnapshot(snapshot); snapshot.count = 2;
    snapshot.sensors[0].id = 1; snapshot.sensors[0].available = true; snapshot.sensors[0].unit = SensorUnit::celsius;
    snapshot.sensors[1] = snapshot.sensors[0]; snapshot.sensors[1].id = 2; snapshot.sensors[1].unit = SensorUnit::watts;
    for (std::uint64_t i = 1; i <= 10; ++i) { snapshot.sequence = i; graph.Update(snapshot, i * 1000U); }
    Expect(graph.Series(0).count == 5 && graph.Series(0).Timestamp(0) == 6000U, "time window evicts at actual slow sample cadence");
    Expect(graph.Series(1).count == 0, "imported mixed-unit series is rejected at model boundary");
    snapshot.sequence++; snapshot.sensors[0].available = false; graph.Update(snapshot, 11000);
    snapshot.sequence++; snapshot.sensors[0].available = true; graph.Update(snapshot, 12000);
    Expect(graph.Series(0).BreakBefore(graph.Series(0).count - 1), "missing sample leaves explicit graph break");
    graph.Update(snapshot, 20000);
    Expect(graph.Series(0).count == 0, "expired history is pruned even without a new sequence");

    graph.Clear();
    ResetSnapshot(snapshot); snapshot.count = 2;
    snapshot.sensors[0].id = 1; snapshot.sensors[0].available = true; snapshot.sensors[0].unit = SensorUnit::celsius;
    snapshot.sensors[1] = snapshot.sensors[0]; snapshot.sensors[1].id = 2;
    for (std::uint64_t tick = 1; tick <= 3; ++tick) { snapshot.sequence = tick; graph.Update(snapshot, tick * 1000U); }
    snapshot.sensors[0] = snapshot.sensors[1]; snapshot.count = 1;
    for (std::uint64_t tick = 4; tick <= 5; ++tick) { snapshot.sequence = tick; graph.Update(snapshot, tick * 1000U); }
    Expect(graph.Series(1).count == 3 && !graph.Series(1).available,
        "absent reference sensor preserves sibling history as a gap instead of erasing it");
    snapshot.count = 2; snapshot.sensors[1] = snapshot.sensors[0]; snapshot.sensors[0].id = 1;
    snapshot.sequence = 6; graph.Update(snapshot, 6000U);
    Expect(graph.Series(1).count == 3 && graph.Series(1).Timestamp(0) == 2000U
        && graph.Series(1).BreakBefore(graph.Series(1).count - 1),
        "reference recovery keeps unexpired sibling samples and breaks the line across the outage");

    AppSettings favorites;
    ResetSnapshot(snapshot); snapshot.count = 1; snapshot.sensors[0].id = 1; snapshot.sensors[0].available = true;
    snapshot.sensors[0].kind = SensorKind::utilization;
    Expect(!InitializeDefaultFavorites(snapshot, favorites) && !favorites.favorites_initialized, "usage-only startup leaves defaults pending");
    snapshot.sensors[0].kind = SensorKind::temperature;
    wcscpy_s(snapshot.sensors[0].name.data(), snapshot.sensors[0].name.size(), L"Core (Tctl/Tdie)");
    Expect(InitializeDefaultFavorites(snapshot, favorites) && favorites.IsFavorite(1), "delayed CPU default appears");
    Expect(favorites.RemoveFavorite(1), "default can be removed while another category is pending");
    Expect(!InitializeDefaultFavorites(snapshot, favorites) && !favorites.IsFavorite(1), "removed completed category stays removed");

    const auto path = std::filesystem::temp_directory_path() / (L"HardwareScope-repair-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    {
        AsyncSettingsWriter writer(path);
        AppSettings settings;
        for (unsigned i = 0; i < 100; ++i) { settings.refresh_interval_ms = 100 + i; writer.Request(settings); }
    }
    SettingsStore store(path);
    AppSettings loaded;
    Expect(store.Load(loaded) && loaded.refresh_interval_ms == 199, "bounded async settings writer flushes latest value on destruction");
    { std::ofstream file(path, std::ios::binary | std::ios::trunc); file << "schema_version=1\neasy_temperature_enabled=false\n"; }
    Expect(store.Load(loaded) && !loaded.favorites_only, "missing Favorites key preserves EZ Temp migration");
    { std::ofstream file(path, std::ios::binary | std::ios::trunc); file << std::string(300U * 1024U, 'x'); }
    loaded.refresh_interval_ms = 123;
    Expect(!store.Load(loaded) && loaded.refresh_interval_ms == 123, "oversized import is rejected without changing destination");
    std::filesystem::remove(path);

    SnapshotStore snapshots;
    SensorWorker worker(snapshots, nullptr, nullptr);
    worker.Start(std::chrono::milliseconds{10000});
    std::this_thread::sleep_for(std::chrono::milliseconds{40});
    const auto before = snapshots.LatestSequence();
    worker.ConfigureFps(false, true, 100, 500);
    worker.ConfigureInterval(std::chrono::milliseconds{100});
    for (int attempt = 0; attempt < 100 && snapshots.LatestSequence() <= before + 1U; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    Expect(snapshots.LatestSequence() > before + 1U, "live polling change wakes the worker without restarting or resetting sequence");
    worker.Stop();
    Expect(!worker.Running(), "worker stop joins safely");
    Expect(!IsKnownGameExecutable(L"Notes.exe", L"D:\\Games\\Notes.exe"), "generic Games directory is not sufficient game evidence");
}

void TestFrameSampleBridgeReconnect() {
    using namespace hardwarescope;
    wchar_t mapping_name[128]{};
    static_cast<void>(swprintf_s(mapping_name, L"Local\\HardwareScope.FrameSamples.UnitTest.%lu",
        GetCurrentProcessId()));
    const auto mapping_handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0U, static_cast<DWORD>(sizeof(SharedFrameSampleMapping)), mapping_name);
    Expect(mapping_handle != nullptr, "isolated frame bridge mapping is created");
    if (mapping_handle == nullptr) return;
    auto* const mapping = static_cast<SharedFrameSampleMapping*>(MapViewOfFile(
        mapping_handle, FILE_MAP_ALL_ACCESS, 0U, 0U, sizeof(SharedFrameSampleMapping)));
    Expect(mapping != nullptr, "isolated frame bridge mapping is writable");
    if (mapping == nullptr) {
        CloseHandle(mapping_handle);
        return;
    }
    std::memset(mapping, 0, sizeof(*mapping));
    LARGE_INTEGER frequency{}, now{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    mapping->magic = kFrameSampleBridgeMagic;
    mapping->version = kFrameSampleBridgeVersion;
    mapping->header_size = static_cast<std::uint32_t>(offsetof(SharedFrameSampleMapping, records));
    mapping->record_size = sizeof(SharedFrameSample);
    mapping->capacity = kFrameSampleBridgeCapacity;
    mapping->qpc_frequency = static_cast<std::uint64_t>(frequency.QuadPart);
    mapping->producer_instance = 111U;
    static_cast<void>(InterlockedExchange64(&mapping->producer_heartbeat_qpc, now.QuadPart));

    const auto publish = [&](const std::uint64_t sequence, const bool valid = true) noexcept {
        auto& record = mapping->records[(sequence - 1U) % mapping->records.size()];
        record.interval_end_qpc = sequence * 100U;
        record.duration_nanoseconds = 10'000'000U + sequence;
        record.segment_generation = 1U;
        record.opaque_stream_token = 7U;
        record.flags = sequence == 1U ? kFrameSampleSegmentStart : 0U;
        record.process_id = 77U;
        static_cast<void>(InterlockedExchange64(&record.publication_stamp,
            valid ? static_cast<LONG64>(sequence * 2U) : 0));
        static_cast<void>(InterlockedExchange64(&mapping->write_sequence,
            static_cast<LONG64>(sequence)));
    };
    const auto publish_statistics = [&](const std::uint32_t fps) noexcept {
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
        mapping->statistics.capture_active = 1U;
        mapping->statistics.recent_presents = 1U;
        mapping->statistics.low_ready = 1U;
        mapping->statistics.frames_per_second = fps;
        mapping->statistics.process_id = 77U;
        mapping->statistics.segment_generation = 1U;
        mapping->statistics.evaluation_qpc = static_cast<std::uint64_t>(now.QuadPart);
        mapping->statistics.last_interval_qpc = 300U;
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
    };

    publish(1U);
    publish(2U);
    publish(3U);
    publish_statistics(144U);
    {
        FrameSampleBridgeClient client{
            mapping_name, std::chrono::milliseconds{0}, std::chrono::seconds{5}};
        auto collected = std::make_unique<FrameSampleBatch>();
        Expect(client.Collect(*collected) && collected->producer_changed && collected->count == 3U
                && collected->lost_samples == 0U && collected->statistics.frames_per_second == 144U,
            "initial isolated frame bridge connection drains retained records and fresh statistics");

        client.Close();
        publish(4U);
        publish(5U);
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence)); // writer contention
        Expect(client.Collect(*collected) && !collected->producer_changed
                && collected->count == 2U && collected->samples[0].sequence == 4U
                && collected->samples[1].sequence == 5U && collected->lost_samples == 0U,
            "same-producer reconnect resumes after the prior cursor without replay or fabricated loss");
        Expect(collected->statistics.channel_available
                && collected->statistics.frames_per_second == 144U,
            "brief statistics seqlock contention retains the bounded same-producer last-good value");
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));

        static_cast<void>(InterlockedExchange64(&mapping->producer_heartbeat_qpc, 1));
        Expect(!client.Collect(*collected), "stale frame producer heartbeat disconnects the transport");
        QueryPerformanceCounter(&now);
        static_cast<void>(InterlockedExchange64(&mapping->producer_heartbeat_qpc, now.QuadPart));
        Expect(client.Collect(*collected) && !collected->producer_changed
                && collected->count == 0U && collected->lost_samples == 0U,
            "heartbeat recovery reconnects to the same producer without replaying retained frames");

        client.Close();
        publish(6U, false);
        publish(7U);
        Expect(client.Collect(*collected) && collected->count == 1U
                && collected->samples[0].sequence == 7U && collected->lost_samples == 1U,
            "same-producer reconnect reports an unread invalid record once and continues forward");

        client.Close();
        constexpr std::uint64_t overwritten_latest = kFrameSampleBridgeCapacity + 12U;
        for (std::uint64_t sequence = 13U; sequence <= overwritten_latest; ++sequence)
            publish(sequence);
        QueryPerformanceCounter(&now);
        static_cast<void>(InterlockedExchange64(&mapping->producer_heartbeat_qpc, now.QuadPart));
        Expect(client.Collect(*collected) && collected->count == kFrameSampleBridgeCapacity
                && collected->samples[0].sequence == 13U
                && collected->samples[collected->count - 1U].sequence == overwritten_latest
                && collected->lost_samples == 5U,
            "same-producer reconnect clamps to the retained ring and reports exact overwrite loss");

        client.Close();
        mapping->producer_instance = 222U;
        publish(1U);
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
        QueryPerformanceCounter(&now);
        static_cast<void>(InterlockedExchange64(&mapping->producer_heartbeat_qpc, now.QuadPart));
        Expect(client.Collect(*collected) && collected->producer_changed
                && collected->count == 1U && collected->samples[0].sequence == 1U
                && collected->lost_samples == 0U,
            "a genuinely new producer rebases its lower sequence without charging loss");
        Expect(!collected->statistics.channel_available,
            "statistics cached for the prior producer are never reused after an identity change");
    }

    // Use a separate short-grace reader so expiration coverage is deterministic
    // without making the reconnect success path sensitive to scheduler pauses.
    static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
    publish_statistics(200U);
    {
        FrameSampleBridgeClient expiring_client{
            mapping_name, std::chrono::milliseconds{0}, std::chrono::milliseconds{1}};
        auto collected = std::make_unique<FrameSampleBatch>();
        Expect(expiring_client.Collect(*collected)
                && collected->statistics.frames_per_second == 200U,
            "short-grace statistics reader captures a coherent baseline");
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
        Expect(expiring_client.Collect(*collected)
                && !collected->statistics.channel_available,
            "last-good frame statistics expire after their bounded contention grace period");
        mapping->statistics.frames_per_second = 240U;
        static_cast<void>(InterlockedIncrement64(&mapping->statistics_sequence));
        Expect(expiring_client.Collect(*collected)
                && collected->statistics.channel_available
                && collected->statistics.frames_per_second == 240U,
            "a coherent statistics publication recovers immediately after cache expiry");
    }

    auto duplicate_guard = std::make_unique<FrameSampleStore>();
    auto batch = std::make_unique<FrameSampleBatch>();
    batch->producer_instance = 500U;
    batch->producer_changed = true;
    batch->count = 3U;
    for (std::size_t index{}; index < batch->count; ++index)
        batch->samples[index].sequence = index + 1U;
    duplicate_guard->Publish(*batch);
    batch->producer_changed = true; // defensive coverage for an older reconnecting client
    batch->count = 4U;
    batch->samples[3].sequence = 4U;
    duplicate_guard->Publish(*batch);
    std::uint64_t sample_cursor{}, loss_cursor{};
    auto drained = std::make_unique<FrameSampleBatch>();
    duplicate_guard->ReadSince(sample_cursor, loss_cursor, *drained);
    Expect(drained->count == 4U && drained->samples[0].sequence == 1U
            && drained->samples[3].sequence == 4U && drained->lost_samples == 0U,
        "same-producer duplicate defense preserves unread records and forwards only new sequences");
    batch->Reset();
    batch->producer_instance = 501U;
    batch->producer_changed = true;
    batch->count = 1U;
    batch->samples[0].sequence = 1U;
    duplicate_guard->Publish(*batch);
    duplicate_guard->ReadSince(sample_cursor, loss_cursor, *drained);
    Expect(drained->count == 1U && drained->samples[0].sequence == 1U
            && drained->lost_samples == 0U,
        "duplicate defense accepts a lower sequence from a genuinely new producer");

    UnmapViewOfFile(mapping);
    CloseHandle(mapping_handle);
}

void TestPerFrameTelemetry() {
    using namespace hardwarescope;
    AppSettings frame_graph_settings;
    frame_graph_settings.osd_graph_sensor_ids = {42U, kFpsFrameTimeSensorId, 0U, 0U};
    frame_graph_settings.osd_graph_sensor_count = 2U;
    frame_graph_settings.Normalize();
    Expect(frame_graph_settings.osd_graph_sensor_count == 1U
        && frame_graph_settings.osd_graph_sensor_ids[0] == kFpsFrameTimeSensorId,
        "per-frame frametime source remains exclusive from aggregate graph lines");
    Expect(!FrameLowReady(99U, 5'000.0), "1% low waits for 100 eligible intervals");
    Expect(!FrameLowReady(150U, 4'999.0), "1% low waits for five seconds of eligible coverage");
    Expect(FrameLowReady(150U, 5'000.0), "1% low readiness requires both count and coverage");
    Expect(std::abs(FrameBudgetMilliseconds(60U) - 16.6666667) < 0.0001
            && std::abs(FrameBudgetMilliseconds(120U) - 8.3333333) < 0.0001
            && std::abs(FrameBudgetMilliseconds(144U) - 6.9444444) < 0.0001
            && std::abs(FrameBudgetMilliseconds(240U) - 4.1666667) < 0.0001,
        "target FPS converts to exact independent millisecond budgets");
    Expect(sizeof(SharedFrameSample) == 48U && kFrameSampleBridgeCapacity == 4'096U,
        "versioned frame transport keeps its bounded 48-byte record layout");
    Expect(kFrameSampleBridgeVersion == 2U && FrameGraphHistory::kCapacity >= 360U * 300U,
        "v2 transport and graph storage cover 360 FPS long views within explicit bounds");

    auto history = std::make_unique<FrameGraphHistory>();
    auto batch = std::make_unique<FrameSampleBatch>();
    constexpr std::uint64_t frequency = 1'000'000U;
    constexpr std::uint64_t step = frequency / 165U;
    std::uint64_t qpc = frequency;
    std::uint64_t sequence{};
    bool spike_written{};
    for (std::size_t frame{}; frame < 4'950U; ++frame) {
        if (batch->count == batch->samples.size()) {
            batch->qpc_frequency = frequency;
            batch->statistics.channel_available = true;
            batch->statistics.capture_active = true;
            batch->statistics.evaluation_qpc = qpc;
            batch->statistics.last_interval_qpc = qpc;
            history->Append(*batch);
            batch->Reset();
        }
        qpc += step;
        const bool spike = frame == 2'475U;
        auto& sample = batch->samples[batch->count++];
        sample.sequence = ++sequence;
        sample.interval_end_qpc = qpc;
        sample.duration_nanoseconds = spike ? 60'000'000U : 6'060'000U;
        sample.segment_generation = 1U;
        sample.flags = frame == 0U ? kFrameSampleSegmentStart : 0U;
        spike_written = spike_written || spike;
    }
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.capture_active = true;
    batch->statistics.low_ready = true;
    batch->statistics.interval_count = 4'950U;
    batch->statistics.achieved_coverage_milliseconds = 30'000U;
    batch->statistics.evaluation_qpc = qpc;
    batch->statistics.last_interval_qpc = qpc;
    history->Append(*batch);
    std::array<FrameEnvelopeBucket, 240U> envelope{};
    Expect(spike_written && history->BuildEnvelope(30U, qpc, envelope) != 0U,
        "165 FPS history builds a 240-pixel envelope");
    double maximum{};
    for (const auto& bucket_value : envelope) {
        if (bucket_value.has_data) maximum = std::max(maximum, bucket_value.maximum_milliseconds);
    }
    Expect(maximum >= 60.0, "a single 60 ms hitch survives per-pixel downsampling");

    auto store = std::make_unique<FrameSampleStore>();
    batch->Reset();
    for (std::size_t index{}; index < batch->samples.size(); ++index) {
        batch->samples[index].sequence = index + 1U;
    }
    batch->count = batch->samples.size();
    batch->qpc_frequency = frequency;
    store->Publish(*batch);
    batch->Reset();
    for (std::size_t index{}; index < 1'000U; ++index) {
        batch->samples[index].sequence = 4'097U + index;
    }
    batch->count = 1'000U;
    batch->qpc_frequency = frequency;
    store->Publish(*batch);
    std::uint64_t sample_cursor{};
    std::uint64_t loss_cursor{};
    auto drained = std::make_unique<FrameSampleBatch>();
    store->ReadSince(sample_cursor, loss_cursor, *drained);
    Expect(drained->count == FrameSampleStore::kCapacity && drained->lost_samples == 1'000U,
        "app-side ring reports exact overwrite loss instead of hiding it");

    auto loss_history = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->count = 1U;
    batch->samples[0].sequence = 10U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency;
    loss_history->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->lost_samples = 2U;
    batch->count = 1U;
    batch->samples[0].sequence = 13U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency + 1U;
    loss_history->Append(*batch);
    Expect(loss_history->CumulativeLoss() == 2U,
        "reported loss and the matching service sequence gap are charged exactly once");

    auto within_batch_loss = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->count = 1U;
    batch->samples[0].sequence = 10U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency;
    within_batch_loss->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->lost_samples = 1U;
    batch->count = 2U;
    batch->samples[0].sequence = 11U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency + 100'000U;
    batch->samples[1].sequence = 13U;
    batch->samples[1].process_id = 10U;
    batch->samples[1].segment_generation = 1U;
    batch->samples[1].interval_end_qpc = frequency + 200'000U;
    within_batch_loss->Append(*batch);
    std::array<FrameEnvelopeBucket, 16U> loss_envelope{};
    static_cast<void>(within_batch_loss->BuildEnvelope(
        1U, frequency + 200'000U, loss_envelope));
    const auto continuity_breaks = std::count_if(
        loss_envelope.begin(), loss_envelope.end(), [](const FrameEnvelopeBucket& bucket) noexcept {
            return bucket.has_data && bucket.break_before;
        });
    Expect(within_batch_loss->CumulativeLoss() == 1U && continuity_breaks == 1,
        "a later hole in one batch is counted once and creates one continuity break");
    Expect(!within_batch_loss->BreakBefore(1U) && within_batch_loss->BreakBefore(2U),
        "an in-batch loss break is placed on the exact sample after the service-sequence hole");

    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->lost_samples = 3U;
    batch->count = 3U;
    batch->samples[0].sequence = 14U;
    batch->samples[1].sequence = 16U;
    batch->samples[2].sequence = 19U;
    for (std::size_t index{}; index < batch->count; ++index) {
        batch->samples[index].process_id = 10U;
        batch->samples[index].segment_generation = 1U;
        batch->samples[index].interval_end_qpc = batch->samples[index].sequence;
    }
    within_batch_loss->Append(*batch);
    Expect(within_batch_loss->CumulativeLoss() == 4U,
        "reported credit is consumed across multiple later holes in the same batch");
    Expect(!within_batch_loss->BreakBefore(3U) && within_batch_loss->BreakBefore(4U)
            && within_batch_loss->BreakBefore(5U),
        "multiple holes create breaks only at each exact discontinuous service sequence");

    auto tail_loss = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->count = 1U;
    batch->samples[0].sequence = 10U;
    batch->samples[0].process_id = 10U;
    tail_loss->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->lost_samples = 1U;
    batch->count = 1U;
    batch->samples[0].sequence = 11U;
    batch->samples[0].process_id = 10U;
    tail_loss->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->count = 1U;
    batch->samples[0].sequence = 13U;
    batch->samples[0].process_id = 10U;
    tail_loss->Append(*batch);
    Expect(tail_loss->CumulativeLoss() == 1U && !tail_loss->BreakBefore(1U)
            && tail_loss->BreakBefore(2U),
        "loss reported at a batch tail creates one break at the next batch's exact hole");
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->lost_samples = 1U;
    batch->count = 1U;
    batch->samples[0].sequence = 14U;
    batch->samples[0].process_id = 10U;
    tail_loss->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->count = 1U;
    batch->samples[0].sequence = 15U;
    batch->samples[0].process_id = 10U;
    tail_loss->Append(*batch);
    batch->samples[0].sequence = 17U;
    tail_loss->Append(*batch);
    Expect(tail_loss->CumulativeLoss() == 3U && !tail_loss->BreakBefore(3U)
            && !tail_loss->BreakBefore(4U) && tail_loss->BreakBefore(5U),
        "unmatched credit expires without an early break and cannot hide a later exact gap");

    auto loss_only = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->count = 1U;
    batch->samples[0].sequence = 20U;
    batch->samples[0].process_id = 10U;
    loss_only->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->lost_samples = 1U;
    loss_only->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->count = 1U;
    batch->samples[0].sequence = 22U;
    batch->samples[0].process_id = 10U;
    loss_only->Append(*batch);
    Expect(loss_only->CumulativeLoss() == 1U && !loss_only->BreakBefore(0U)
            && loss_only->BreakBefore(1U),
        "a loss-only batch defers its visual break until the following sequence hole");

    auto no_prior_sequence = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->lost_samples = 1U;
    batch->count = 2U;
    batch->samples[0].sequence = 30U;
    batch->samples[1].sequence = 31U;
    batch->samples[0].process_id = batch->samples[1].process_id = 10U;
    no_prior_sequence->Append(*batch);
    Expect(no_prior_sequence->CumulativeLoss() == 1U
            && !no_prior_sequence->BreakBefore(0U) && !no_prior_sequence->BreakBefore(1U),
        "reported loss with no prior sequence does not invent a represented graph edge");
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->lost_samples = 10U;
    loss_history->Append(*batch);
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->count = 1U;
    batch->samples[0].sequence = 24U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency + 2U;
    loss_history->Append(*batch);
    Expect(loss_history->CumulativeLoss() == 12U,
        "reported loss credit survives an empty batch and de-duplicates the next gap");
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->lost_samples = 2U;
    batch->count = 1U;
    batch->samples[0].sequence = 25U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency + 3U;
    loss_history->Append(*batch);
    Expect(loss_history->CumulativeLoss() == 14U,
        "an independently reported loss without a sequence gap is still visible exactly once");
    const auto same_game_count = loss_history->Count();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->producer_instance = 2U;
    batch->producer_changed = true;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 10U;
    batch->count = 1U;
    batch->samples[0].sequence = 1U;
    batch->samples[0].process_id = 10U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = frequency + 4U;
    loss_history->Append(*batch);
    Expect(loss_history->Count() == same_game_count + 1U,
        "a service restart preserves same-game graph history while breaking continuity");

    auto restart_store = std::make_unique<FrameSampleStore>();
    batch->Reset();
    batch->producer_instance = 1U;
    batch->count = 1U;
    batch->samples[0].sequence = 99U;
    restart_store->Publish(*batch);
    std::uint64_t restart_cursor{};
    std::uint64_t restart_loss_cursor{};
    restart_store->ReadSince(restart_cursor, restart_loss_cursor, *drained);
    batch->Reset();
    batch->producer_instance = 2U;
    batch->producer_changed = true;
    batch->count = 1U;
    batch->samples[0].sequence = 1U;
    restart_store->Publish(*batch);
    restart_store->ReadSince(restart_cursor, restart_loss_cursor, *drained);
    Expect(drained->count == 1U && drained->samples[0].sequence == 1U && drained->lost_samples == 0U,
        "a service generation restart rebases immediately without cursor underflow or invented loss");

    auto mixed_games = std::make_unique<FrameGraphHistory>();
    batch->Reset();
    batch->qpc_frequency = frequency;
    batch->statistics.channel_available = true;
    batch->statistics.process_id = 22U;
    batch->count = 2U;
    batch->samples[0].sequence = 1U;
    batch->samples[0].process_id = 11U;
    batch->samples[0].segment_generation = 1U;
    batch->samples[0].interval_end_qpc = 100U;
    batch->samples[1].sequence = 2U;
    batch->samples[1].process_id = 22U;
    batch->samples[1].segment_generation = 2U;
    batch->samples[1].interval_end_qpc = 200U;
    mixed_games->Append(*batch);
    Expect(mixed_games->Count() == 1U,
        "a mixed transition batch clears the prior game's frame instead of relabeling it");

    auto long_history = std::make_unique<FrameGraphHistory>();
    auto long_batch = std::make_unique<FrameSampleBatch>();
    constexpr std::uint64_t long_step = frequency / 240U;
    std::uint64_t long_qpc{};
    std::uint64_t long_sequence{};
    for (std::size_t frame{}; frame < 72'000U; ++frame) {
        auto& sample = long_batch->samples[long_batch->count++];
        sample.sequence = ++long_sequence;
        sample.process_id = 42U;
        sample.segment_generation = 1U;
        sample.interval_end_qpc = (long_qpc += long_step);
        sample.duration_nanoseconds = 4'166'667U;
        if (long_batch->count == long_batch->samples.size() || frame + 1U == 72'000U) {
            long_batch->qpc_frequency = frequency;
            long_batch->statistics.channel_available = true;
            long_batch->statistics.process_id = 42U;
            long_history->Append(*long_batch);
            long_batch->Reset();
        }
    }
    Expect(long_history->Count() == 72'000U
            && long_history->RetainedCoverageMilliseconds() >= 299'000U,
        "240 FPS retains a truthful five-minute graph window without the old 16K truncation");
}

void BenchmarkSnapshotStore() {
    hardwarescope::SnapshotStore store;
    hardwarescope::SensorSnapshot snapshot{};
    snapshot.count = 7;
    constexpr std::uint64_t iterations = 2'000;
    const auto started = std::chrono::steady_clock::now();
    for (std::uint64_t sequence = 1; sequence <= iterations; ++sequence) {
        snapshot.sequence = sequence;
        store.Publish(snapshot);
        const auto copy = store.ReadLatest();
        if (copy.sequence != sequence) ++failures;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started);
    std::cout << "Snapshot publish+read: " << elapsed.count() << " us for " << iterations << " iterations\n";
    Expect(elapsed < std::chrono::seconds{2}, "snapshot handoff benchmark stays bounded");
}

} // namespace

int RunFeatureTests();

int main() {
    TestWindowRegions();
    TestSnapshotStore();
    TestSensorWorker();
    TestSensorPublishCadence();
    TestGraphHistory();
    TestGraphOutageClock();
    TestFpsEventFreshness();
    TestPresentMonFlushKeepalive();
    TestPresentMonRestartThrottle();
    TestPresentMonSnapshotOrdering();
    TestSettingsStore();
    TestOsdModel();
    TestHotspotOsd();
    TestProcessorUsageMath();
    TestStorageTemperatureValidation();
    TestGpuTemperatureValidation();
    TestAmdPmLogDecoding();
    TestGpuAndBoardIdentityMappings();
    TestDdr5TemperatureConversion();
    TestFrameRateTracker();
    TestOnePercentLowMath();
    TestGameClassification();
    TestStartupCommand();
    TestServiceBinaryPath();
    TestUiPalettes();
    TestGameProfiles();
    TestSessionRecorder();
    TestSensorViewModel();
    TestUpdateManifestAndVerification();
    TestVerifiedFileLock();
    TestMonitoringControl();
    TestLegacySettingsMigration();
    TestRepairRegressions();
    TestFrameSampleBridgeReconnect();
    TestPerFrameTelemetry();
    TestSensorExplanations();
    BenchmarkSnapshotStore();
    failures += RunFeatureTests();
    if (failures != 0) {
        std::cerr << failures << " native foundation test(s) failed\n";
        return 1;
    }
    std::cout << "OK: HardwareScope 2.0 native foundation tests passed\n";
    return 0;
}
