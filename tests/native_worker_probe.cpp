#include "hardwarescope/sensor_worker.hpp"
#include "hardwarescope/sensor_bridge.hpp"
#include "hardwarescope/frame_sample_bridge.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <string_view>
#include <thread>

namespace {

void Published(void* const context, const std::uint64_t sequence) noexcept {
    static_cast<std::atomic<std::uint64_t>*>(context)->store(sequence, std::memory_order_release);
}

} // namespace

int RunPassiveFpsProbe() {
    hardwarescope::SensorBridgeClient sensor_bridge;
    hardwarescope::FrameSampleBridgeClient frame_bridge;
    auto frame_batch = std::make_unique<hardwarescope::FrameSampleBatch>();
    hardwarescope::SensorSnapshot latest{};
    LARGE_INTEGER probe_started{};
    QueryPerformanceCounter(&probe_started);
    std::uint64_t boundary_qpc = static_cast<std::uint64_t>(probe_started.QuadPart);
    std::uint64_t frame_count{};
    std::uint64_t frame_loss{};
    std::uint64_t statistics_publications{};
    std::uint64_t last_statistics_qpc{};
    std::uint64_t final_qpc_frequency{};
    std::uint64_t producer_instance{};
    std::uint32_t active_process_id{};
    hardwarescope::FrameTelemetryStatistics final_statistics{};
    bool frame_domain_established{};
    bool fps_seen{};
    bool capture_live{};
    int followup_polls{};

    for (int attempt{}; attempt < 288 && (!fps_seen || followup_polls < 48); ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
        hardwarescope::SensorSnapshot candidate{};
        if (sensor_bridge.Collect(candidate)) {
            latest = candidate;
            const auto end = latest.sensors.begin() + latest.count;
            const auto fps = std::find_if(latest.sensors.begin(), end, [](const auto& sensor) {
                return sensor.id == hardwarescope::kFpsSensorId && sensor.available;
            });
            if (fps != end) {
                if (!fps_seen) {
                    fps_seen = true;
                    last_statistics_qpc = 0U;
                    statistics_publications = 0U;
                }
            }
        }

        if (frame_bridge.Collect(*frame_batch)) {
            if (frame_batch->producer_changed || producer_instance != frame_batch->producer_instance) {
                producer_instance = frame_batch->producer_instance;
                active_process_id = 0U;
                frame_domain_established = false;
                frame_count = 0U;
                frame_loss = 0U;
                last_statistics_qpc = 0U;
                statistics_publications = 0U;
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                boundary_qpc = (std::max)(boundary_qpc, static_cast<std::uint64_t>(now.QuadPart));
            }
            const auto process_id = frame_batch->statistics.process_id;
            if (process_id != active_process_id) {
                active_process_id = process_id;
                frame_domain_established = false;
                frame_count = 0U;
                frame_loss = 0U;
                last_statistics_qpc = 0U;
                statistics_publications = 0U;
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                boundary_qpc = (std::max)(boundary_qpc, static_cast<std::uint64_t>(now.QuadPart));
            }
            const auto domain_was_established = frame_domain_established;
            std::uint64_t fresh{};
            for (std::size_t index{}; index < frame_batch->count; ++index) {
                const auto& sample = frame_batch->samples[index];
                if (sample.interval_end_qpc >= boundary_qpc && process_id != 0U
                    && sample.process_id == process_id) ++fresh;
            }
            if (fresh != 0U) frame_domain_established = true;
            frame_count += fresh;
            // Once the fresh producer/game domain is established, loss-only
            // batches are part of the same continuity result too.
            if (domain_was_established || fresh != 0U) frame_loss += frame_batch->lost_samples;
            final_statistics = frame_batch->statistics;
            final_qpc_frequency = frame_batch->qpc_frequency;
            if (fps_seen && final_statistics.evaluation_qpc != 0U) {
                if (last_statistics_qpc == 0U) {
                    last_statistics_qpc = final_statistics.evaluation_qpc;
                } else if (last_statistics_qpc != final_statistics.evaluation_qpc) {
                    last_statistics_qpc = final_statistics.evaluation_qpc;
                    ++statistics_publications;
                }
            }
            capture_live = final_statistics.capture_active
                && frame_batch->statistics.recent_presents && process_id != 0U;
        }
        if (fps_seen) ++followup_polls;
    }

    const auto fps = std::find_if(latest.sensors.begin(), latest.sensors.begin() + latest.count, [](const auto& sensor) {
        return sensor.id == hardwarescope::kFpsSensorId && sensor.available;
    });
    LARGE_INTEGER finished{};
    QueryPerformanceCounter(&finished);
    const auto finished_qpc = static_cast<std::uint64_t>(finished.QuadPart);
    const auto evaluation_fresh = final_qpc_frequency != 0U && final_statistics.evaluation_qpc != 0U
        && final_statistics.evaluation_qpc <= finished_qpc
        && finished_qpc - final_statistics.evaluation_qpc <= final_qpc_frequency / 2U;
    const auto presentation_fresh = final_qpc_frequency != 0U && final_statistics.last_interval_qpc != 0U
        && final_statistics.last_interval_qpc <= finished_qpc
        && finished_qpc - final_statistics.last_interval_qpc <= final_qpc_frequency * 5U / 2U;
    const auto evaluation_age_milliseconds = evaluation_fresh
        ? (finished_qpc - final_statistics.evaluation_qpc) * 1'000U / final_qpc_frequency
        : UINT64_MAX;
    std::wcout << L"Fresh frame-statistics publications after FPS: " << statistics_publications << L"\n"
               << L"Latest sensor count: " << latest.count << L"\n"
               << L"FPS: " << (fps == latest.sensors.begin() + latest.count ? L"-" : std::to_wstring(fps->current)) << L"\n"
               << L"Validated producer/PID: " << producer_instance << L"/" << active_process_id << L"\n"
               << L"Final statistics age: "
               << (evaluation_age_milliseconds == UINT64_MAX ? L"stale" : std::to_wstring(evaluation_age_milliseconds) + L" ms") << L"\n"
               << L"Fresh per-frame intervals: " << frame_count << L"\n"
               << L"Per-frame transport loss: " << frame_loss << L"\n";
    if (!fps_seen || fps == latest.sensors.begin() + latest.count || !capture_live
        || !final_statistics.channel_available || final_statistics.process_id != active_process_id
        || producer_instance == 0U || !evaluation_fresh || !presentation_fresh) {
        std::cerr << "FAIL: the installed app/service controller did not expose live FPS capture\n";
        return 1;
    }
    if (statistics_publications < 16U || statistics_publications > 32U) {
        std::cerr << "FAIL: frame statistics did not settle near the service's 50 ms publication cadence\n";
        return 1;
    }
    if (frame_count < 8U || frame_loss != 0U) {
        std::cerr << "FAIL: per-frame channel did not deliver a continuous fresh interval stream\n";
        return 1;
    }
    return 0;
}

int wmain(const int argument_count, wchar_t** arguments) {
    const auto expect_fps = argument_count == 2 && std::wstring_view{arguments[1]} == L"--expect-fps";
    // The installed app remains the trusted monitoring-control server. This
    // qualification mode is a read-only consumer and never owns the pipe or
    // changes the active target.
    if (expect_fps) return RunPassiveFpsProbe();
    hardwarescope::SnapshotStore store;
    hardwarescope::FrameSampleStore frame_store;
    std::atomic<std::uint64_t> sequence{};
    hardwarescope::SensorWorker worker(store, &Published, &sequence,
        hardwarescope::SensorWorkerMode::native, GetModuleHandleW(nullptr), &frame_store);
    worker.ConfigureFps(true, true, 100U, 500U);
    worker.Start(std::chrono::milliseconds{750});
    std::uint64_t frame_cursor{};
    std::uint64_t loss_cursor{};
    std::uint64_t frame_count{};
    std::uint64_t frame_loss{};
    LARGE_INTEGER probe_started{};
    QueryPerformanceCounter(&probe_started);
    const auto frame_batch = std::make_unique<hardwarescope::FrameSampleBatch>();
    const auto drain_frames = [&]() noexcept {
        frame_store.ReadSince(frame_cursor, loss_cursor, *frame_batch);
        const auto status = worker.Status();
        std::uint64_t fresh{};
        for (std::size_t index{}; index < frame_batch->count; ++index) {
            const auto& sample = frame_batch->samples[index];
            if (sample.interval_end_qpc >= static_cast<std::uint64_t>(probe_started.QuadPart)
                && status.game_process_id != 0U && sample.process_id == status.game_process_id) ++fresh;
        }
        frame_count += fresh;
        if (frame_count != 0U || fresh != 0U) frame_loss += frame_batch->lost_samples;
    };
    std::uint64_t sequence_when_fps_appeared{};
    if (expect_fps) {
        for (int attempt = 0; attempt < 240 && sequence_when_fps_appeared == 0U; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds{25});
            drain_frames();
            const auto candidate = store.ReadLatest();
            const auto frame = std::find_if(candidate.sensors.begin(), candidate.sensors.begin() + candidate.count, [](const auto& sensor) {
                return sensor.id == hardwarescope::kFpsSensorId && sensor.available;
            });
            if (frame != candidate.sensors.begin() + candidate.count) {
                sequence_when_fps_appeared = sequence.load(std::memory_order_acquire);
            }
        }
        for (int attempt{}; attempt < 48; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds{25});
            drain_frames();
        }
    } else {
        std::this_thread::sleep_for(std::chrono::milliseconds{4'000});
    }
    const auto final_status = worker.Status();
    worker.Stop();
    drain_frames();
    const auto snapshot = store.ReadLatest();
    const auto fps = std::find_if(snapshot.sensors.begin(), snapshot.sensors.begin() + snapshot.count, [](const auto& sensor) {
        return sensor.id == hardwarescope::kFpsSensorId && sensor.available;
    });
    std::wcout << L"Published snapshots: " << sequence.load(std::memory_order_acquire) << L"\n"
               << L"Latest sensor count: " << snapshot.count << L"\n"
               << L"FPS: " << (fps == snapshot.sensors.begin() + snapshot.count ? L"-" : std::to_wstring(fps->current)) << L"\n"
               << L"Per-frame intervals: " << frame_count << L"\n"
               << L"Per-frame transport loss: " << frame_loss << L"\n";
    const auto published = sequence.load(std::memory_order_acquire);
    const auto fps_cadence_samples = sequence_when_fps_appeared == 0U ? 0U : published - sequence_when_fps_appeared;
    if (expect_fps && (fps_cadence_samples < 8U || fps_cadence_samples > 16U)) {
        std::cerr << "FAIL: active FPS publishing did not settle near its independent 100 ms cadence\n";
        return 1;
    }
    if (!expect_fps && (published < 4U || published > 10U)) {
        std::cerr << "FAIL: desktop publishing did not fall back to the lightweight hardware cadence\n";
        return 1;
    }
    if (expect_fps != (fps != snapshot.sensors.begin() + snapshot.count)
        || (expect_fps && final_status.fps != hardwarescope::FpsCaptureState::live)) {
        std::cerr << "FAIL: game-only frame sensor presence did not match the running-game state\n";
        return 1;
    }
    if (expect_fps && (frame_count < 8U || frame_loss != 0U)) {
        std::cerr << "FAIL: per-frame channel did not deliver a continuous interval stream\n";
        return 1;
    }
    return 0;
}
