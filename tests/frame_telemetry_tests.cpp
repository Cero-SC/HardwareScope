#include "hardwarescope/app_settings.hpp"
#include "hardwarescope/frame_sample_bridge.hpp"
#include "hardwarescope/frame_telemetry.hpp"
#include "hardwarescope/osd_model.hpp"
#include "hardwarescope/session_recorder.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

namespace {

using namespace hardwarescope;

int frame_failures = 0;

void Expect(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++frame_failures;
    }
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

} // namespace

int RunFrameTelemetryTests() {
    frame_failures = 0;
    TestFrameSampleBridgeReconnect();
    TestPerFrameTelemetry();
    return frame_failures;
}
