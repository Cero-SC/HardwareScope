#include "hardwarescope/frame_sample_bridge.hpp"

#include <sddl.h>

#include <algorithm>
#include <cstring>
#include <type_traits>

namespace hardwarescope {
namespace {

static_assert(std::is_trivially_copyable_v<SharedFrameSample>);
static_assert(sizeof(SharedFrameSample) == 48U);
static_assert((offsetof(SharedFrameSample, publication_stamp) % alignof(LONG64)) == 0U);

std::uint64_t Mix64(std::uint64_t value) noexcept {
    value += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

std::uint64_t ReadPublished(const volatile LONG64& value) noexcept {
    // Shared 64-bit fields are naturally aligned. An aligned volatile load is
    // atomic on the supported x64 target and is safe for a FILE_MAP_READ view.
    const auto result = value;
    MemoryBarrier();
    return static_cast<std::uint64_t>(std::max<LONG64>(0, result));
}

bool CopyStatistics(
    const SharedFrameSampleMapping& source,
    FrameTelemetryStatistics& result) noexcept {
    SharedFrameStatistics copy{};
    bool copied{};
    for (int attempt{}; attempt < 4; ++attempt) {
        const auto before = source.statistics_sequence;
        if ((before & 1) != 0) continue;
        MemoryBarrier();
        copy = source.statistics;
        MemoryBarrier();
        const auto after = source.statistics_sequence;
        if (before == after && (after & 1) == 0) {
            copied = true;
            break;
        }
    }
    if (!copied) return false;
    result = {};
    result.channel_available = true;
    result.capture_active = copy.capture_active != 0U;
    result.recent_presents = copy.recent_presents != 0U;
    result.low_ready = copy.low_ready != 0U;
    result.capacity_limited = copy.capacity_limited != 0U;
    result.frames_per_second = copy.frames_per_second;
    result.one_percent_low_frames_per_second = copy.one_percent_low_frames_per_second;
    result.interval_count = copy.interval_count;
    result.tail_count = copy.tail_count;
    result.process_id = copy.process_id;
    result.low_interval_count = copy.low_interval_count;
    result.requested_window_milliseconds = copy.requested_window_milliseconds;
    result.achieved_coverage_milliseconds = copy.achieved_coverage_milliseconds;
    result.low_coverage_milliseconds = copy.low_coverage_milliseconds;
    result.segment_generation = copy.segment_generation;
    result.last_sample_sequence = copy.last_sample_sequence;
    result.low_last_sample_sequence = copy.low_last_sample_sequence;
    result.evaluation_qpc = copy.evaluation_qpc;
    result.last_interval_qpc = copy.last_interval_qpc;
    result.low_evaluation_qpc = copy.low_evaluation_qpc;
    return true;
}

} // namespace

FrameSamplePublisher::~FrameSamplePublisher() { Close(); }

bool FrameSamplePublisher::Initialize() noexcept {
    Close();
    PSECURITY_DESCRIPTOR descriptor{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GR;;;BA)(A;;GR;;;BU)", SDDL_REVISION_1, &descriptor, nullptr)) return false;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0U,
        static_cast<DWORD>(sizeof(SharedFrameSampleMapping)), kFrameSampleBridgeName);
    LocalFree(descriptor);
    if (mapping_ == nullptr) return false;
    shared_ = static_cast<SharedFrameSampleMapping*>(MapViewOfFile(
        mapping_, FILE_MAP_ALL_ACCESS, 0U, 0U, sizeof(SharedFrameSampleMapping)));
    if (shared_ == nullptr) {
        Close();
        return false;
    }
    std::memset(shared_, 0, sizeof(*shared_));
    LARGE_INTEGER frequency{}, now{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    producer_instance_ = Mix64(static_cast<std::uint64_t>(now.QuadPart)
        ^ (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32U) ^ GetTickCount64());
    shared_->magic = kFrameSampleBridgeMagic;
    shared_->version = kFrameSampleBridgeVersion;
    shared_->header_size = static_cast<std::uint32_t>(offsetof(SharedFrameSampleMapping, records));
    shared_->record_size = sizeof(SharedFrameSample);
    shared_->capacity = kFrameSampleBridgeCapacity;
    shared_->qpc_frequency = frequency.QuadPart > 0 ? static_cast<std::uint64_t>(frequency.QuadPart) : 0U;
    shared_->producer_instance = producer_instance_;
    static_cast<void>(InterlockedExchange64(&shared_->producer_heartbeat_qpc, now.QuadPart));
    return shared_->qpc_frequency != 0U;
}

void FrameSamplePublisher::Publish(const FrameSample& sample) noexcept {
    if (shared_ == nullptr) return;
    // The callback is the sole sample producer. The shared committed sequence
    // is also the cross-thread statistics watermark; publish it only after the
    // record seqlock is complete.
    const auto sequence = ReadPublished(shared_->write_sequence) + 1U;
    auto& destination = shared_->records[(sequence - 1U) % shared_->records.size()];
    static_cast<void>(InterlockedExchange64(&destination.publication_stamp, static_cast<LONG64>(sequence * 2U + 1U)));
    MemoryBarrier();
    destination.interval_end_qpc = sample.interval_end_qpc;
    destination.duration_nanoseconds = sample.duration_nanoseconds;
    destination.segment_generation = sample.segment_generation;
    destination.opaque_stream_token = Mix64(sample.opaque_stream_token ^ producer_instance_);
    destination.flags = sample.flags;
    destination.process_id = sample.process_id;
    MemoryBarrier();
    static_cast<void>(InterlockedExchange64(&destination.publication_stamp, static_cast<LONG64>(sequence * 2U)));
    static_cast<void>(InterlockedExchange64(&shared_->write_sequence, static_cast<LONG64>(sequence)));
}

void FrameSamplePublisher::PublishStatistics(const FrameTelemetryStatistics& statistics) noexcept {
    if (shared_ == nullptr) return;
    const auto watermark_for = [this, &statistics](const std::uint64_t endpoint_qpc) noexcept {
        if (endpoint_qpc == 0U) return std::uint64_t{};
        auto sequence = ReadPublished(shared_->write_sequence);
        const auto oldest = sequence > shared_->records.size()
            ? sequence - shared_->records.size() + 1U : 1U;
        while (sequence >= oldest) {
            const auto& record = shared_->records[(sequence - 1U) % shared_->records.size()];
            const auto before = ReadPublished(record.publication_stamp);
            if (before == sequence * 2U) {
                const auto interval_end_qpc = record.interval_end_qpc;
                const auto segment_generation = record.segment_generation;
                const auto process_id = record.process_id;
                MemoryBarrier();
                const auto after = ReadPublished(record.publication_stamp);
                if (after == before && interval_end_qpc == endpoint_qpc
                    && segment_generation == statistics.segment_generation
                    && process_id == statistics.process_id) return sequence;
            }
            --sequence;
        }
        return std::uint64_t{};
    };
    const auto statistics_watermark = watermark_for(statistics.last_interval_qpc);
    const auto low_watermark = watermark_for(statistics.low_evaluation_qpc);
    static_cast<void>(InterlockedIncrement64(&shared_->statistics_sequence));
    MemoryBarrier();
    auto& destination = shared_->statistics;
    destination.capture_active = statistics.capture_active ? 1U : 0U;
    destination.recent_presents = statistics.recent_presents ? 1U : 0U;
    destination.low_ready = statistics.low_ready ? 1U : 0U;
    destination.capacity_limited = statistics.capacity_limited ? 1U : 0U;
    destination.frames_per_second = statistics.frames_per_second;
    destination.one_percent_low_frames_per_second = statistics.one_percent_low_frames_per_second;
    destination.interval_count = statistics.interval_count;
    destination.tail_count = statistics.tail_count;
    destination.process_id = statistics.process_id;
    destination.low_interval_count = statistics.low_interval_count;
    destination.requested_window_milliseconds = statistics.requested_window_milliseconds;
    destination.achieved_coverage_milliseconds = statistics.achieved_coverage_milliseconds;
    destination.low_coverage_milliseconds = statistics.low_coverage_milliseconds;
    destination.segment_generation = statistics.segment_generation;
    destination.last_sample_sequence = statistics_watermark;
    destination.low_last_sample_sequence = low_watermark;
    destination.evaluation_qpc = statistics.evaluation_qpc;
    destination.last_interval_qpc = statistics.last_interval_qpc;
    destination.low_evaluation_qpc = statistics.low_evaluation_qpc;
    MemoryBarrier();
    static_cast<void>(InterlockedIncrement64(&shared_->statistics_sequence));
    LARGE_INTEGER heartbeat{};
    QueryPerformanceCounter(&heartbeat);
    static_cast<void>(InterlockedExchange64(&shared_->producer_heartbeat_qpc, heartbeat.QuadPart));
}

void FrameSamplePublisher::Close() noexcept {
    if (shared_ != nullptr) UnmapViewOfFile(shared_);
    if (mapping_ != nullptr) CloseHandle(mapping_);
    shared_ = nullptr;
    mapping_ = nullptr;
    producer_instance_ = 0U;
}

FrameSampleBridgeClient::~FrameSampleBridgeClient() { Close(); }

bool FrameSampleBridgeClient::Connect() noexcept {
    if (shared_ != nullptr) return true;
    const auto now = std::chrono::steady_clock::now();
    if (last_connect_attempt_ != std::chrono::steady_clock::time_point{}
        && now - last_connect_attempt_ < reconnect_delay_) return false;
    last_connect_attempt_ = now;
    mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, mapping_name_.data());
    if (mapping_ == nullptr) return false;
    shared_ = static_cast<const SharedFrameSampleMapping*>(MapViewOfFile(
        mapping_, FILE_MAP_READ, 0U, 0U, sizeof(SharedFrameSampleMapping)));
    if (shared_ == nullptr || shared_->magic != kFrameSampleBridgeMagic
        || shared_->version != kFrameSampleBridgeVersion
        || shared_->header_size != offsetof(SharedFrameSampleMapping, records)
        || shared_->record_size != sizeof(SharedFrameSample)
        || shared_->capacity != kFrameSampleBridgeCapacity
        || shared_->qpc_frequency == 0U) {
        Close();
        return false;
    }
    const auto connected_producer = shared_->producer_instance;
    const LONG64 committed_sequence = shared_->write_sequence;
    const auto latest = committed_sequence > 0 ? static_cast<std::uint64_t>(committed_sequence) : 0U;
    if (producer_instance_ == 0U || connected_producer != producer_instance_) {
        producer_instance_ = connected_producer;
        announce_producer_change_ = true;
        // Joining a new live producer is not packet loss: start at the oldest
        // retained record and report loss only after establishing a cursor.
        read_sequence_ = latest > kFrameSampleBridgeCapacity
            ? latest - kFrameSampleBridgeCapacity
            : 0U;
        last_good_statistics_ = {};
        statistics_producer_instance_ = 0U;
        last_good_statistics_time_ = {};
    }
    return true;
}

bool FrameSampleBridgeClient::Collect(FrameSampleBatch& destination) noexcept {
    destination.Reset();
    if (!Connect()) return false;
    if (shared_->producer_instance != producer_instance_) {
        Close();
        return false;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const auto heartbeat = ReadPublished(shared_->producer_heartbeat_qpc);
    if (heartbeat == 0U || static_cast<std::uint64_t>(now.QuadPart) < heartbeat
        || static_cast<std::uint64_t>(now.QuadPart) - heartbeat > shared_->qpc_frequency * 5U) {
        // A retained mapping can outlive its producer while this process holds
        // a handle. Drop it so a restarted service can establish a new object.
        Close();
        return false;
    }
    destination.qpc_frequency = shared_->qpc_frequency;
    destination.producer_instance = producer_instance_;
    destination.producer_changed = announce_producer_change_;
    announce_producer_change_ = false;
    FrameTelemetryStatistics statistics{};
    const auto statistics_time = std::chrono::steady_clock::now();
    if (CopyStatistics(*shared_, statistics)) {
        destination.statistics = statistics;
        last_good_statistics_ = statistics;
        statistics_producer_instance_ = producer_instance_;
        last_good_statistics_time_ = statistics_time;
    } else if (statistics_producer_instance_ == producer_instance_
        && last_good_statistics_time_ != std::chrono::steady_clock::time_point{}
        && statistics_time - last_good_statistics_time_ <= statistics_cache_max_age_) {
        destination.statistics = last_good_statistics_;
    }
    const LONG64 committed_sequence = shared_->write_sequence;
    auto latest = committed_sequence > 0 ? static_cast<std::uint64_t>(committed_sequence) : 0U;
    if (latest < read_sequence_) {
        destination.lost_samples = 1U;
        read_sequence_ = 0U;
    }
    const auto first_available = latest > kFrameSampleBridgeCapacity
        ? latest - kFrameSampleBridgeCapacity + 1U
        : 1U;
    auto next = read_sequence_ + 1U;
    if (next < first_available) {
        destination.lost_samples += first_available - next;
        next = first_available;
    }
    for (auto sequence = next; sequence <= latest && destination.count < destination.samples.size(); ++sequence) {
        const auto& source = shared_->records[(sequence - 1U) % shared_->records.size()];
        const auto expected = static_cast<LONG64>(sequence * 2U);
        const auto before = source.publication_stamp;
        if (before != expected) {
            ++destination.lost_samples;
            read_sequence_ = sequence;
            continue;
        }
        MemoryBarrier();
        FrameSample sample{};
        sample.sequence = sequence;
        sample.interval_end_qpc = source.interval_end_qpc;
        sample.duration_nanoseconds = source.duration_nanoseconds;
        sample.segment_generation = source.segment_generation;
        sample.opaque_stream_token = source.opaque_stream_token;
        sample.flags = source.flags;
        sample.process_id = source.process_id;
        MemoryBarrier();
        const auto after = source.publication_stamp;
        if (after != before) {
            ++destination.lost_samples;
            read_sequence_ = sequence;
            continue;
        }
        destination.samples[destination.count++] = sample;
        read_sequence_ = sequence;
    }
    return true;
}

void FrameSampleBridgeClient::Close() noexcept {
    if (shared_ != nullptr) UnmapViewOfFile(shared_);
    if (mapping_ != nullptr) CloseHandle(mapping_);
    shared_ = nullptr;
    mapping_ = nullptr;
}

} // namespace hardwarescope
