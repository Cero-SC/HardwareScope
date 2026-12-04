#pragma once

#include "hardwarescope/frame_telemetry.hpp"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <cwchar>

namespace hardwarescope {

inline constexpr wchar_t kFrameSampleBridgeName[] = L"Global\\HardwareScope.FrameSamples.v2";
inline constexpr std::uint32_t kFrameSampleBridgeMagic = 0x53465248U; // HRFS
inline constexpr std::uint32_t kFrameSampleBridgeVersion = 2U;
inline constexpr std::size_t kFrameSampleBridgeCapacity = 4'096U;

struct alignas(8) SharedFrameSample final {
    volatile LONG64 publication_stamp{};
    std::uint64_t interval_end_qpc{};
    std::uint64_t duration_nanoseconds{};
    std::uint64_t segment_generation{};
    std::uint64_t opaque_stream_token{};
    std::uint32_t flags{};
    std::uint32_t process_id{};
};

struct SharedFrameStatistics final {
    std::uint32_t capture_active{};
    std::uint32_t recent_presents{};
    std::uint32_t low_ready{};
    std::uint32_t capacity_limited{};
    std::uint32_t frames_per_second{};
    std::uint32_t one_percent_low_frames_per_second{};
    std::uint32_t interval_count{};
    std::uint32_t tail_count{};
    std::uint32_t process_id{};
    std::uint32_t low_interval_count{};
    std::uint64_t requested_window_milliseconds{};
    std::uint64_t achieved_coverage_milliseconds{};
    std::uint64_t low_coverage_milliseconds{};
    std::uint64_t segment_generation{};
    std::uint64_t last_sample_sequence{};
    std::uint64_t low_last_sample_sequence{};
    std::uint64_t evaluation_qpc{};
    std::uint64_t last_interval_qpc{};
    std::uint64_t low_evaluation_qpc{};
};

struct alignas(8) SharedFrameSampleMapping final {
    std::uint32_t magic{};
    std::uint32_t version{};
    std::uint32_t header_size{};
    std::uint32_t record_size{};
    std::uint32_t capacity{};
    std::uint32_t reserved{};
    std::uint64_t qpc_frequency{};
    std::uint64_t producer_instance{};
    volatile LONG64 producer_heartbeat_qpc{};
    volatile LONG64 write_sequence{};
    volatile LONG64 statistics_sequence{};
    SharedFrameStatistics statistics{};
    std::array<SharedFrameSample, kFrameSampleBridgeCapacity> records{};
};

class FrameSamplePublisher final {
public:
    ~FrameSamplePublisher();
    [[nodiscard]] bool Initialize() noexcept;
    void Publish(const FrameSample& sample) noexcept;
    void PublishStatistics(const FrameTelemetryStatistics& statistics) noexcept;
    void Close() noexcept;

private:
    HANDLE mapping_{};
    SharedFrameSampleMapping* shared_{};
    std::uint64_t producer_instance_{};
};

class FrameSampleBridgeClient final {
public:
    explicit FrameSampleBridgeClient(
        const wchar_t* mapping_name = kFrameSampleBridgeName,
        std::chrono::milliseconds reconnect_delay = std::chrono::seconds{1},
        std::chrono::milliseconds statistics_cache_max_age = std::chrono::seconds{1}) noexcept
        : reconnect_delay_(reconnect_delay),
          statistics_cache_max_age_(statistics_cache_max_age) {
        static_cast<void>(wcsncpy_s(mapping_name_.data(), mapping_name_.size(),
            mapping_name != nullptr ? mapping_name : kFrameSampleBridgeName, _TRUNCATE));
    }
    ~FrameSampleBridgeClient();
    [[nodiscard]] bool Collect(FrameSampleBatch& destination) noexcept;
    void Close() noexcept;

private:
    [[nodiscard]] bool Connect() noexcept;

    HANDLE mapping_{};
    const SharedFrameSampleMapping* shared_{};
    std::uint64_t read_sequence_{};
    std::uint64_t producer_instance_{};
    bool announce_producer_change_{};
    std::chrono::steady_clock::time_point last_connect_attempt_{};
    std::array<wchar_t, 260U> mapping_name_{};
    std::chrono::milliseconds reconnect_delay_{};
    std::chrono::milliseconds statistics_cache_max_age_{};
    FrameTelemetryStatistics last_good_statistics_{};
    std::uint64_t statistics_producer_instance_{};
    std::chrono::steady_clock::time_point last_good_statistics_time_{};
};

} // namespace hardwarescope
