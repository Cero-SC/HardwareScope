#pragma once

#include "hardwarescope/frame_telemetry.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <optional>
#include <thread>
#include <utility>

namespace hardwarescope {

struct PresentMonCsvSample final {
    double milliseconds{};
    bool new_stream{};
    std::uint64_t present_tick_milliseconds{};
    std::uint64_t present_qpc{};
    std::uint64_t stream_token{};
};

// Bounded stream selection; statistics never combine different swap chains.
class PresentMonCsvStream final {
public:
    [[nodiscard]] std::optional<PresentMonCsvSample> Consume(
        std::string_view line, std::uint32_t process_id, std::uint64_t now,
        std::uint64_t qpc_now = 0U, std::uint64_t qpc_frequency = 0U) noexcept;
private:
    struct Stream { std::uint64_t id{}; std::uint32_t count{}; };
    std::array<Stream, 8> streams_{};
    std::size_t interval_column_{std::string_view::npos};
    std::size_t process_column_{std::string_view::npos};
    std::size_t chain_column_{std::string_view::npos};
    std::size_t qpc_column_{std::string_view::npos};
    std::uint64_t selected_{};
    std::uint64_t window_tick_{};
    std::uint64_t last_selected_tick_{};
    bool reset_pending_{true};
};

struct PresentMonFpsReading final {
    bool capture_active{};
    bool available{};
    bool low_ready{};
    bool capacity_limited{};
    std::uint32_t frames_per_second{};
    std::uint32_t one_percent_low_frames_per_second{};
    double frame_time_milliseconds{};
    std::uint64_t frame_qpc{};
    std::uint64_t evaluation_qpc{};
    std::uint64_t low_frame_qpc{};
    std::size_t low_interval_count{};
    std::uint64_t low_coverage_milliseconds{};
    std::size_t interval_count{};
    std::size_t one_percent_tail_count{};
    std::uint64_t achieved_coverage_milliseconds{};
    std::uint64_t requested_window_milliseconds{60'000U};
    std::uint64_t segment_generation{};
    std::uint32_t process_id{};
    std::array<wchar_t, 64U> application{};
};

struct PresentMonSnapshotTime final {
    std::uint64_t tick_milliseconds{};
    std::uint64_t qpc{};
};

// Snapshot clocks are sampled only after the same mutex used by the frame
// writer is acquired. Keeping this small seam public lets deterministic tests
// verify the ordering without constructing a runner or touching an ETW session.
template<class Mutex, class Clock, class Capture>
decltype(auto) CapturePresentMonSnapshot(
    Mutex& mutex, Clock&& clock, Capture&& capture) {
    const std::scoped_lock lock(mutex);
    return std::invoke(std::forward<Capture>(capture),
        std::invoke(std::forward<Clock>(clock)));
}

[[nodiscard]] constexpr bool PresentMonFrameIsFresh(
    const std::uint64_t now, const std::uint64_t last_frame_tick) noexcept {
    return now < last_frame_tick || now - last_frame_tick <= 2'500U;
}

[[nodiscard]] FrameTelemetryStatistics BuildFrameTelemetryStatistics(
    const PresentMonFpsReading& reading, bool channel_available) noexcept;

// Callers serialize SetTarget and Stop. The service uses a dedicated control
// thread so synchronous ETW/process transitions cannot delay sensor publishing.
// Keep the session-control decision testable without starting ETW or PresentMon.
class PresentMonFlushKeepalive final {
public:
    template<class Clock, class Flush>
    [[nodiscard]] bool Poll(const std::uint32_t requested_target, const std::uint32_t active_target,
        const bool child_alive, const wchar_t* const session_name, Clock&& clock, Flush&& flush) noexcept {
        if (requested_target == 0U || requested_target != active_target || !child_alive
            || session_name == nullptr || *session_name == L'\0') return false;
        if (clock() < next_tick_) return false;
        const auto result = flush(session_name);
        // Deadline starts after the synchronous ETW control call completes.
        next_tick_ = clock() + (result == ERROR_SUCCESS || result == ERROR_WMI_INSTANCE_NOT_FOUND ? 100U : 5'000U);
        return true;
    }

    void Reset() noexcept { next_tick_ = 0U; }

private:
    ULONGLONG next_tick_{};
};

// A successful CreateProcess does not prove that PresentMon can sustain capture.
// Keep the start deadline armed across a quick child exit to avoid a respawn loop.
class PresentMonRestartThrottle final {
public:
    [[nodiscard]] bool NeedsTransition(const std::uint32_t requested_target,
        const std::uint32_t active_target, const bool child_alive, const ULONGLONG now) const noexcept {
        if (requested_target != active_target) return true;
        return requested_target != 0U && !child_alive && now >= next_start_attempt_tick_;
    }

    void Arm(const ULONGLONG now) noexcept { next_start_attempt_tick_ = now + 2'000U; }

private:
    ULONGLONG next_start_attempt_tick_{};
};

class PresentMonFpsRunner final {
public:
    using FrameSampleCallback = void (*)(void* context, const FrameSample& sample) noexcept;

    PresentMonFpsRunner();
    ~PresentMonFpsRunner();

    PresentMonFpsRunner(const PresentMonFpsRunner&) = delete;
    PresentMonFpsRunner& operator=(const PresentMonFpsRunner&) = delete;

    void SetTarget(std::uint32_t process_id, std::uint32_t smoothing_milliseconds) noexcept;
    void SetFrameSampleCallback(FrameSampleCallback callback, void* context) noexcept;
    [[nodiscard]] PresentMonFpsReading Snapshot() const noexcept;
    void Stop() noexcept;

private:
    void Start(std::uint32_t process_id) noexcept;
    void ReadOutput(std::stop_token token, HANDLE pipe, std::uint32_t process_id) noexcept;
    void RecordInterval(double milliseconds, std::uint32_t process_id, bool new_stream,
        std::uint64_t present_tick, std::uint64_t present_qpc, std::uint64_t stream_token) noexcept;
    [[nodiscard]] std::wstring RuntimePath() const;
    static void CleanupOrphanedSessions() noexcept;

    mutable std::mutex mutex_;
    std::jthread reader_thread_{};
    HANDLE process_{};
    HANDLE pipe_{};
    std::atomic<std::uint32_t> target_process_id_{};
    std::atomic<std::uint32_t> smoothing_milliseconds_{500U};
    PresentMonRestartThrottle restart_throttle_{};
    PresentMonFlushKeepalive flush_keepalive_{};
    static constexpr std::size_t kMaximumIntervals = 16'384U;
    static constexpr double kHistoryMilliseconds = 60'000.0;

    std::array<double, kMaximumIntervals> intervals_{};
    std::size_t interval_first_{};
    std::size_t interval_count_{};
    double interval_total_{};
    std::uint64_t segment_generation_{};
    ULONGLONG last_capacity_eviction_tick_{};
    ULONGLONG last_frame_tick_{};
    std::uint64_t last_frame_qpc_{};
    mutable ULONGLONG last_percentile_tick_{};
    mutable std::uint32_t cached_one_percent_low_{};
    mutable std::uint64_t cached_low_frame_qpc_{};
    mutable std::size_t cached_low_interval_count_{};
    mutable std::uint64_t cached_low_coverage_milliseconds_{};
    mutable std::array<double, kMaximumIntervals> percentile_scratch_{};
    std::array<wchar_t, 64U> application_{};
    std::atomic<FrameSampleCallback> frame_sample_callback_{};
    std::atomic<void*> frame_sample_context_{};
};

[[nodiscard]] std::uint32_t CalculateOnePercentLowFps(double* intervals, std::size_t count) noexcept;

} // namespace hardwarescope
