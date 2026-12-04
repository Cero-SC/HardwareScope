#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>

namespace hardwarescope {

constexpr std::uint32_t kFrameSampleSegmentStart = 1U << 0U;
constexpr std::uint32_t kFrameSampleTransportGap = 1U << 1U;

struct FrameSample final {
    std::uint64_t sequence{};
    std::uint64_t interval_end_qpc{};
    std::uint64_t duration_nanoseconds{};
    std::uint64_t segment_generation{};
    std::uint64_t opaque_stream_token{};
    std::uint32_t flags{};
    std::uint32_t process_id{};
};

struct FrameTelemetryStatistics final {
    bool channel_available{};
    bool capture_active{};
    bool recent_presents{};
    bool low_ready{};
    bool capacity_limited{};
    std::uint32_t frames_per_second{};
    std::uint32_t one_percent_low_frames_per_second{};
    std::uint32_t interval_count{};
    std::uint32_t tail_count{};
    std::uint32_t process_id{};
    std::uint64_t requested_window_milliseconds{60'000U};
    std::uint64_t achieved_coverage_milliseconds{};
    std::uint64_t low_coverage_milliseconds{};
    std::uint64_t segment_generation{};
    std::uint64_t last_sample_sequence{};
    std::uint64_t low_last_sample_sequence{};
    std::uint64_t evaluation_qpc{};
    std::uint64_t last_interval_qpc{};
    std::uint64_t low_evaluation_qpc{};
    std::uint32_t low_interval_count{};
};

struct FrameSampleBatch final {
    static constexpr std::size_t kMaximumSamples = 4'096U;

    std::array<FrameSample, kMaximumSamples> samples{};
    std::size_t count{};
    std::uint64_t lost_samples{};
    std::uint64_t qpc_frequency{};
    std::uint64_t producer_instance{};
    bool producer_changed{};
    FrameTelemetryStatistics statistics{};

    void Reset() noexcept {
        count = 0U;
        lost_samples = 0U;
        qpc_frequency = 0U;
        producer_instance = 0U;
        producer_changed = false;
        statistics = {};
    }
};

// The worker drains the service channel and publishes into this second bounded
// ring. This prevents a blocked UI thread from silently turning transport loss
// into an apparently smooth graph.
class FrameSampleStore final {
public:
    static constexpr std::size_t kCapacity = 4'096U;

    void Publish(const FrameSampleBatch& batch) noexcept;
    void MarkUnavailable() noexcept;
    void ReadSince(
        std::uint64_t& sample_cursor,
        std::uint64_t& loss_cursor,
        FrameSampleBatch& destination) const noexcept;

private:
    struct Entry final {
        std::uint64_t local_sequence{};
        FrameSample sample{};
    };

    mutable std::mutex mutex_{};
    std::array<Entry, kCapacity> entries_{};
    std::uint64_t published_sequence_{};
    std::uint64_t cumulative_loss_{};
    std::uint64_t qpc_frequency_{};
    std::uint64_t producer_instance_{};
    std::uint64_t last_service_sequence_{};
    FrameTelemetryStatistics statistics_{};
};

struct FrameEnvelopeBucket final {
    bool has_data{};
    bool break_before{};
    double minimum_milliseconds{};
    double maximum_milliseconds{};
    double first_milliseconds{};
    double last_milliseconds{};
    std::uint32_t sample_count{};
};

enum class FrameGraphState : std::uint8_t {
    unavailable,
    waiting,
    warming,
    live,
    no_recent_presents,
    capture_gap,
};

class FrameGraphHistory final {
public:
    // Five minutes at more than 400 FPS while remaining strictly bounded.
    static constexpr std::size_t kCapacity = 131'072U;

    void Append(const FrameSampleBatch& batch) noexcept;
    void Clear() noexcept;
    [[nodiscard]] std::size_t BuildEnvelope(
        std::uint32_t view_seconds,
        std::uint64_t now_qpc,
        std::span<FrameEnvelopeBucket> buckets,
        std::uint64_t minimum_qpc = 0U) const noexcept;
    [[nodiscard]] FrameGraphState State(std::uint64_t now_qpc) const noexcept;
    [[nodiscard]] std::wstring StatusText(std::uint64_t now_qpc) const;
    [[nodiscard]] const FrameTelemetryStatistics& Statistics() const noexcept { return statistics_; }
    [[nodiscard]] std::uint64_t QpcFrequency() const noexcept { return qpc_frequency_; }
    [[nodiscard]] double LatestMilliseconds() const noexcept { return latest_milliseconds_; }
    [[nodiscard]] std::size_t Count() const noexcept { return count_; }
    [[nodiscard]] bool BreakBefore(std::size_t index) const noexcept {
        return index < count_ && points_[(first_ + index) % points_.size()].break_before;
    }
    [[nodiscard]] std::uint64_t RetainedCoverageMilliseconds() const noexcept;
    [[nodiscard]] std::uint64_t CumulativeLoss() const noexcept { return cumulative_loss_; }

private:
    struct Point final {
        std::uint64_t interval_end_qpc{};
        std::uint64_t duration_nanoseconds{};
        std::uint64_t segment_generation{};
        bool break_before{};
    };

    std::array<Point, kCapacity> points_{};
    std::size_t first_{};
    std::size_t count_{};
    std::uint64_t qpc_frequency_{};
    std::uint64_t last_service_sequence_{};
    std::uint64_t cumulative_loss_{};
    std::uint64_t reported_loss_credit_{};
    std::uint64_t last_loss_qpc_{};
    std::uint64_t last_segment_generation_{};
    std::uint32_t process_id_{};
    std::uint64_t producer_instance_{};
    bool break_pending_{};
    double latest_milliseconds_{};
    FrameTelemetryStatistics statistics_{};
};

[[nodiscard]] constexpr double FrameBudgetMilliseconds(const std::uint32_t target_fps) noexcept {
    return target_fps == 0U ? 0.0 : 1'000.0 / static_cast<double>(target_fps);
}

[[nodiscard]] constexpr bool FrameLowReady(
    const std::size_t interval_count,
    const double coverage_milliseconds) noexcept {
    return interval_count >= 100U && coverage_milliseconds >= 5'000.0;
}

} // namespace hardwarescope
